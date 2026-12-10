#include "audio.h"
#include "audio_waveform.h"
#include "board.h"
#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <string.h>

#define RATE 16000
#define CAPACITY (RATE*2)
#define CHUNK 256
#define DMA_DESCRIPTORS 4
#define IO_TIMEOUT_MS 50
static i2s_chan_handle_t s_rx,s_tx;
static bool s_rx_running,s_tx_running,s_tx_primed;
static int16_t *s_recording;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static audio_status_t s_state;
static SemaphoreHandle_t s_wake, s_amp_gate;
static audio_mode_t s_command;
static audio_cue_t s_cue;
static bool s_cancel,s_quiesced,s_busy;
static bool s_mic_shutdown_hold;
static esp_err_t s_stop_error;

audio_status_t audio_status(void)
{
    portENTER_CRITICAL(&s_lock);audio_status_t s=s_state;portEXIT_CRITICAL(&s_lock);return s;
}
static bool cancelled(void)
{
    portENTER_CRITICAL(&s_lock);bool stop=s_cancel||s_quiesced;portEXIT_CRITICAL(&s_lock);return stop;
}
static bool enable_amp(void)
{
    /* Serialize the GPIO change with cancel/quiesce in task context. */
    BaseType_t locked = xSemaphoreTake(s_amp_gate, portMAX_DELAY);
    if (locked != pdTRUE)
    {
        return false;
    }
    portENTER_CRITICAL(&s_lock);
    bool active = !s_cancel && !s_quiesced;
    portEXIT_CRITICAL(&s_lock);
    if (active)
    {
        board_amp_enable(true);
    }
    xSemaphoreGive(s_amp_gate);
    return active;
}
static void stop_mic_clock(void)
{
    /* Disabled I2S need not leave BCLK low. Route GPIO output explicitly for clock-off mode. */
    gpio_set_level(BOARD_MIC_CLK_GPIO,0);
    esp_rom_gpio_connect_out_signal(BOARD_MIC_CLK_GPIO,SIG_GPIO_OUT_IDX,false,false);
    gpio_set_direction(BOARD_MIC_CLK_GPIO,GPIO_MODE_OUTPUT);
}
static esp_err_t create_tx(void)
{
    i2s_chan_config_t tx=I2S_CHANNEL_DEFAULT_CONFIG(BOARD_AMP_I2S_PORT,I2S_ROLE_MASTER);
    tx.dma_desc_num=DMA_DESCRIPTORS;tx.dma_frame_num=CHUNK;tx.auto_clear_after_cb=true;
    esp_err_t ret=i2s_new_channel(&tx,&s_tx,NULL);
    if(ret!=ESP_OK)return ret;
    i2s_std_config_t std={
        .clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg=I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,I2S_SLOT_MODE_STEREO),
        .gpio_cfg={.mclk=I2S_GPIO_UNUSED,.bclk=BOARD_AMP_BCLK_GPIO,.ws=BOARD_AMP_WS_GPIO,
                   .dout=BOARD_AMP_DATA_GPIO,.din=I2S_GPIO_UNUSED},
    };
    ret=i2s_channel_init_std_mode(s_tx,&std);
    if(ret!=ESP_OK){i2s_del_channel(s_tx);s_tx=NULL;}
    s_tx_primed=false;
    return ret;
}
static void discard_tx(void)
{
    /* Only delete a stopped channel. Keep a failed stop retryable with EN low. */
    if(s_tx&&!s_tx_running&&i2s_del_channel(s_tx)==ESP_OK)s_tx=NULL;
    s_tx_primed=false;
}
static esp_err_t preload_silence(const void *silence,size_t chunk_bytes)
{
    if(s_tx_primed)return ESP_OK;
    size_t remaining=DMA_DESCRIPTORS*CHUNK*2*sizeof(int32_t);
    while(remaining) {
        size_t requested=remaining<chunk_bytes?remaining:chunk_bytes,loaded=0;
        esp_err_t ret=i2s_channel_preload_data(s_tx,silence,requested,&loaded);
        if(ret!=ESP_OK)return ret;
        if(!loaded||loaded>requested)return ESP_ERR_INVALID_RESPONSE;
        remaining-=loaded;
    }
    s_tx_primed=true;
    return ESP_OK;
}
static esp_err_t prepare_tx(const void *silence,size_t chunk_bytes)
{
    if(s_tx_running) {
        esp_err_t ret=i2s_channel_disable(s_tx);
        if(ret!=ESP_OK)return ret;
        s_tx_running=false;s_tx_primed=false;
    }
    esp_err_t ret=s_tx?ESP_OK:create_tx();
    if(ret==ESP_OK)ret=preload_silence(silence,chunk_bytes);
    if(ret!=ESP_OK)discard_tx();
    return ret;
}
static esp_err_t write_all(const void *data,size_t bytes)
{
    size_t done=0;
    unsigned stalled=0;
    while(done<bytes&&!cancelled()) {
        size_t sent=0;
        esp_err_t ret=i2s_channel_write(s_tx,(const uint8_t*)data+done,bytes-done,&sent,IO_TIMEOUT_MS);
        if(sent>bytes-done)return ESP_ERR_INVALID_RESPONSE;
        done+=sent;
        if(cancelled())return ESP_OK;
        if(ret!=ESP_OK&&ret!=ESP_ERR_TIMEOUT)return ret;
        /* Timeouts may include a partial write; preserve progress before retrying. */
        if(sent)stalled=0;
        else if(ret==ESP_OK||++stalled>=3)return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}
static esp_err_t finish_tx(esp_err_t result,void *silence,size_t chunk_bytes)
{
    board_amp_enable(false);
    if(s_tx_running) {
        esp_err_t stop=i2s_channel_disable(s_tx);
        if(stop!=ESP_OK)return result==ESP_OK?stop:result;
        s_tx_running=false;s_tx_primed=false;
    }
    if(result==ESP_OK&&s_tx) {
        memset(silence,0,chunk_bytes);
        result=preload_silence(silence,chunk_bytes);
    }
    /* Errors discard stale DMA contents; the next request recreates the output. */
    if(result!=ESP_OK)discard_tx();
    return result;
}
static esp_err_t prepare_rx(void)
{
    if(s_rx_running) {
        esp_err_t ret=i2s_channel_disable(s_rx);
        stop_mic_clock();
        if(ret!=ESP_OK)return ret;
        s_rx_running=false;
    }
    if(s_rx)return ESP_OK;
    if(!s_recording)s_recording=heap_caps_malloc(CAPACITY*sizeof(int16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!s_recording){stop_mic_clock();return ESP_ERR_NO_MEM;}
    i2s_chan_config_t rx=I2S_CHANNEL_DEFAULT_CONFIG(BOARD_MIC_I2S_PORT,I2S_ROLE_MASTER);
    rx.dma_desc_num=DMA_DESCRIPTORS;rx.dma_frame_num=CHUNK;
    esp_err_t ret=i2s_new_channel(&rx,NULL,&s_rx);
    if(ret!=ESP_OK)goto fail;
    i2s_pdm_rx_config_t pdm={
        .clk_cfg=I2S_PDM_RX_CLK_DEFAULT_CONFIG(RATE),
        .slot_cfg=I2S_PDM_RX_SLOT_PCM_FMT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_MONO),
        .gpio_cfg={.clk=BOARD_MIC_CLK_GPIO,.din=BOARD_MIC_DATA_GPIO},
    };
    pdm.slot_cfg.slot_mask=I2S_PDM_SLOT_LEFT; /* U10 L/R=GND; U9 is not populated. */
    /* 16 kHz * 128 = 2.048 MHz; LMD2718T261-OA1 limits await datasheet/bench verification. */
    pdm.clk_cfg.dn_sample_mode=I2S_PDM_DSR_16S;
    ret=i2s_channel_init_pdm_rx_mode(s_rx,&pdm);
    if(ret!=ESP_OK)goto fail;
    stop_mic_clock();
    return ESP_OK;
fail:
    if(s_rx){i2s_del_channel(s_rx);s_rx=NULL;}
    heap_caps_free(s_recording);s_recording=NULL;
    stop_mic_clock();
    return ret;
}
static esp_err_t capture(void)
{
    esp_err_t ret=prepare_rx();
    if(ret!=ESP_OK||cancelled())return ret;
    const i2s_pdm_rx_gpio_config_t pins={.clk=BOARD_MIC_CLK_GPIO,.din=BOARD_MIC_DATA_GPIO};
    ret=i2s_channel_reconfig_pdm_rx_gpio(s_rx,&pins);
    if(ret==ESP_OK)ret=i2s_channel_enable(s_rx);
    if(ret!=ESP_OK){stop_mic_clock();return ret;}
    s_rx_running=true;
    int16_t samples[CHUNK];unsigned written=0,discard=RATE/20; /* Provisional 50 ms startup. */
    while(written<CAPACITY && !cancelled()) {
        size_t bytes=0;
        ret=i2s_channel_read(s_rx,samples,sizeof(samples),&bytes,IO_TIMEOUT_MS);
        if(ret!=ESP_OK||!bytes||bytes>sizeof(samples)||bytes%sizeof(int16_t)) {
            if(ret==ESP_OK)ret=ESP_ERR_INVALID_RESPONSE;
            break;
        }
        unsigned count=bytes/sizeof(int16_t),start=0;
        if(discard){start=count<discard?count:discard;discard-=start;}
        uint32_t peak=0;
        for(unsigned i=start;i<count&&written<CAPACITY;i++) {
            int value=samples[i];unsigned magnitude=value<0?-value:value;
            if(magnitude>peak)peak=magnitude;
            s_recording[written++]=samples[i];
        }
        portENTER_CRITICAL(&s_lock);s_state.samples=written;s_state.peak=peak;portEXIT_CRITICAL(&s_lock);
    }
    esp_err_t stop=i2s_channel_disable(s_rx);
    if(stop==ESP_OK)s_rx_running=false;
    stop_mic_clock();
    return ret==ESP_OK?stop:ret;
}
static audio_waveform_t cue_waveform(audio_cue_t cue)
{
    switch(cue) {
    case AUDIO_CUE_NOTICE:return AUDIO_WAVE_NOTICE;
    case AUDIO_CUE_SUCCESS:return AUDIO_WAVE_SUCCESS;
    case AUDIO_CUE_WARNING:return AUDIO_WAVE_WARNING;
    case AUDIO_CUE_ERROR:return AUDIO_WAVE_ERROR;
    default:return AUDIO_WAVE_TEST; /* Existing diagnostic test tone. */
    }
}
static esp_err_t playback(bool tone,audio_cue_t cue)
{
    audio_waveform_t waveform=cue_waveform(cue);
    unsigned total=tone?audio_waveform_length(waveform):audio_status().samples;
    if(!total)return ESP_ERR_INVALID_STATE;
    int32_t frame[CHUNK*2]={0};
    board_amp_enable(false);
    esp_err_t ret=prepare_tx(frame,sizeof(frame));
    if(ret!=ESP_OK)return ret;
    if(cancelled())return finish_tx(ESP_OK,frame,sizeof(frame));
    /* Stabilize BAT_SUB and run silent I2S before asserting the amplifier EN. */
    ret = board_amp_power(true);
    if (ret == ESP_OK)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
        ret = i2s_channel_enable(s_tx);
    }
    if (ret != ESP_OK)
    {
        esp_err_t stopped = finish_tx(ret, frame, sizeof(frame));
        return stopped;
    }
    s_tx_running = true;
    s_tx_primed = false;
    ret = write_all(frame, sizeof(frame));
    if (ret == ESP_OK)
    {
        bool enabled = enable_amp();
        (void)enabled;
    }
    for(unsigned pos=0;ret==ESP_OK&&pos<total&&!cancelled();) {
        unsigned count=total-pos;if(count>CHUNK)count=CHUNK;
        for(unsigned i=0;i<count;i++) {
            int16_t sample=tone?audio_waveform_sample(waveform,pos+i):
                audio_waveform_fade(s_recording[pos+i]/4,pos+i,total);
            frame[2*i]=frame[2*i+1]=(int32_t)sample*65536;
        }
        ret=write_all(frame,count*2*sizeof(int32_t));
        pos+=count;
    }
    if(ret==ESP_OK && !cancelled()) {
        memset(frame,0,sizeof(frame));
        /* More than one ring of silence lets the last sample reach the wire. */
        for(unsigned i=0;i<DMA_DESCRIPTORS+2&&ret==ESP_OK&&!cancelled();i++)
            ret=write_all(frame,sizeof(frame));
    }
    return finish_tx(ret,frame,sizeof(frame));
}
static void audio_task(void *arg)
{
    (void)arg;
    for(;;) {
        xSemaphoreTake(s_wake,portMAX_DELAY);
        portENTER_CRITICAL(&s_lock);
        audio_mode_t command=s_command;audio_cue_t cue=s_cue;s_command=AUDIO_IDLE;
        portEXIT_CRITICAL(&s_lock);
        esp_err_t ret=ESP_OK;
        bool stop = cancelled();
        if (!stop)
        {
            ret = command == AUDIO_RECORDING ? capture() : playback(command == AUDIO_TONE, cue);
        }
        board_amp_enable(false);
        esp_err_t power_result = board_amp_power(false);
        if (ret == ESP_OK)
        {
            ret = power_result;
        }
        portENTER_CRITICAL(&s_lock);
        /* A failed disable leaves DMA ownership uncertain. Fail closed until reboot. */
        if(s_rx_running||s_tx_running) {
            s_stop_error=ret==ESP_OK?ESP_FAIL:ret;ret=s_stop_error;s_state.ready=false;
        }
        s_state.mode=AUDIO_IDLE;s_state.last_error=ret;if(ret!=ESP_OK)s_state.errors++;
        s_busy=false;portEXIT_CRITICAL(&s_lock);
    }
}
static esp_err_t request(audio_mode_t mode,audio_cue_t cue)
{
    portENTER_CRITICAL(&s_lock);
    if(!s_state.ready || s_busy || s_quiesced || s_stop_error!=ESP_OK ||
       (mode==AUDIO_PLAYING&&!s_state.samples)){
        portEXIT_CRITICAL(&s_lock);return ESP_ERR_INVALID_STATE;
    }
    s_cancel=false;s_busy=true;s_command=mode;s_cue=cue;
    s_state.mode=mode;s_state.last_error=ESP_OK;
    if(mode==AUDIO_RECORDING){s_state.samples=0;s_state.peak=0;}
    portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_wake);return ESP_OK;
}
esp_err_t audio_record(void){return request(AUDIO_RECORDING,AUDIO_CUE_COUNT);}
esp_err_t audio_play_recording(void){return request(AUDIO_PLAYING,AUDIO_CUE_COUNT);}
esp_err_t audio_test_tone(void){return request(AUDIO_TONE,AUDIO_CUE_COUNT);}
esp_err_t audio_play_cue(audio_cue_t cue)
{
    if((unsigned)cue>=AUDIO_CUE_COUNT)return ESP_ERR_INVALID_ARG;
    return request(AUDIO_TONE,cue);
}
static bool cancel_playback(bool quiesce)
{
    SemaphoreHandle_t gate = s_amp_gate;
    if (gate)
    {
        BaseType_t locked = xSemaphoreTake(gate, portMAX_DELAY);
        if (locked != pdTRUE)
        {
            return false;
        }
    }
    portENTER_CRITICAL(&s_lock);
    s_cancel = true;
    if (quiesce)
    {
        s_quiesced = true;
    }
    portEXIT_CRITICAL(&s_lock);
    board_amp_enable(false);
    if (gate)
    {
        xSemaphoreGive(gate);
    }
    return true;
}
void audio_cancel(void)
{
    bool cancelled = cancel_playback(false);
    (void)cancelled;
}
esp_err_t audio_quiesce(void)
{
    bool cancelled = cancel_playback(true);
    if (!cancelled)
    {
        return ESP_ERR_TIMEOUT;
    }
    int64_t end=esp_timer_get_time()+1000000;
    while(esp_timer_get_time()<end){
        portENTER_CRITICAL(&s_lock);bool busy=s_busy;esp_err_t stop_error=s_stop_error;portEXIT_CRITICAL(&s_lock);
        if(!busy) {
            board_amp_enable(false);
            return stop_error;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return ESP_ERR_TIMEOUT;
}
esp_err_t audio_shutdown_hold(void)
{
    portENTER_CRITICAL(&s_lock);
    bool safe = s_quiesced && !s_busy && !s_rx_running && s_stop_error == ESP_OK;
    bool held = s_mic_shutdown_hold;
    portEXIT_CRITICAL(&s_lock);
    if (!safe)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (held)
    {
        return ESP_OK;
    }
    esp_err_t result = gpio_set_level(BOARD_MIC_CLK_GPIO, 0);
    if (result == ESP_OK)
    {
        esp_rom_gpio_connect_out_signal(BOARD_MIC_CLK_GPIO, SIG_GPIO_OUT_IDX, false, false);
        result = gpio_set_direction(BOARD_MIC_CLK_GPIO, GPIO_MODE_OUTPUT);
    }
    if (result == ESP_OK)
    {
        result = gpio_hold_en(BOARD_MIC_CLK_GPIO);
    }
    if (result == ESP_OK)
    {
        portENTER_CRITICAL(&s_lock);
        s_mic_shutdown_hold = true;
        portEXIT_CRITICAL(&s_lock);
    }
    return result;
}

esp_err_t audio_shutdown_release(void)
{
    portENTER_CRITICAL(&s_lock);
    bool held = s_mic_shutdown_hold;
    portEXIT_CRITICAL(&s_lock);
    if (!held)
    {
        return ESP_OK;
    }
    esp_err_t result = gpio_hold_dis(BOARD_MIC_CLK_GPIO);
    if (result == ESP_OK)
    {
        portENTER_CRITICAL(&s_lock);
        s_mic_shutdown_hold = false;
        portEXIT_CRITICAL(&s_lock);
    }
    return result;
}

void audio_resume(void){portENTER_CRITICAL(&s_lock);s_quiesced=false;portEXIT_CRITICAL(&s_lock);}
esp_err_t audio_init(void)
{
    portENTER_CRITICAL(&s_lock);
    bool ready=s_state.ready;esp_err_t stop_error=s_stop_error;
    portEXIT_CRITICAL(&s_lock);
    if(stop_error!=ESP_OK)return stop_error;
    if(ready)return ESP_OK;
    esp_err_t hold_result = gpio_hold_dis(BOARD_MIC_CLK_GPIO);
    if (hold_result != ESP_OK)
    {
        return hold_result;
    }
    board_amp_enable(false);
    stop_mic_clock();
    if (!s_amp_gate)
    {
        s_amp_gate = xSemaphoreCreateMutex();
    }
    s_wake = xSemaphoreCreateBinary();
    esp_err_t ret = ESP_ERR_NO_MEM;
    if (!s_wake || !s_amp_gate)
    {
        goto fail;
    }
    ret=create_tx();if(ret!=ESP_OK)goto fail;
    if(xTaskCreate(audio_task,"audio",6144,NULL,5,NULL)!=pdPASS){ret=ESP_ERR_NO_MEM;goto fail;}
    portENTER_CRITICAL(&s_lock);s_state.ready=true;s_state.last_error=ESP_OK;portEXIT_CRITICAL(&s_lock);
    return ESP_OK;
fail:
    discard_tx();
    if(s_wake){vSemaphoreDelete(s_wake);s_wake=NULL;}
    portENTER_CRITICAL(&s_lock);s_state.last_error=ret;portEXIT_CRITICAL(&s_lock);
    return ret;
}
