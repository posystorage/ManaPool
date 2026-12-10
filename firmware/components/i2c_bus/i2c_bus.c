#include "i2c_bus.h"
#include "i2c_bus_policy.h"
#include "board_pins.h"
#include "driver/i2c_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

#define MAX_DEVICES 8
#define MAX_BYTES 16
struct bus_device {i2c_master_dev_handle_t handle;uint8_t address;};
typedef struct {
    bus_device_t device;
    const uint8_t *tx;uint8_t *rx;size_t tx_len,rx_len;
    int64_t deadline;
    esp_err_t result;SemaphoreHandle_t done;
} request_t;
static struct bus_device s_devices[MAX_DEVICES];
static unsigned s_count;
static i2c_master_bus_handle_t s_bus;
static QueueHandle_t s_touch,s_aux;
static SemaphoreHandle_t s_wire;
static SemaphoreHandle_t s_work_ready;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_irq,s_serviced;
static bool s_down,s_initializing,s_paused;
static int64_t s_quiet_until;
static bus_stats_t s_stats;

void IRAM_ATTR i2c_bus_touch_irq_from_isr(void)
{
    portENTER_CRITICAL_ISR(&s_lock);s_irq++;portEXIT_CRITICAL_ISR(&s_lock);
}
uint32_t i2c_bus_touch_irq_sequence(void)
{
    portENTER_CRITICAL(&s_lock);uint32_t seq=s_irq;portEXIT_CRITICAL(&s_lock);return seq;
}
void i2c_bus_touch_serviced(uint32_t seq,bool down,bool initializing)
{
    portENTER_CRITICAL(&s_lock);
    bool activity=s_down||s_initializing||down||initializing;
    s_serviced=seq;s_down=down;s_initializing=initializing;
    if(activity)s_quiet_until=esp_timer_get_time()+10000;
    portEXIT_CRITICAL(&s_lock);
    if (s_work_ready)
    {
        xSemaphoreGive(s_work_ready);
    }
}
bus_stats_t i2c_bus_stats(void)
{
    portENTER_CRITICAL(&s_lock);bus_stats_t stats=s_stats;portEXIT_CRITICAL(&s_lock);return stats;
}
static void complete(request_t *req,esp_err_t result,bool touch,uint32_t elapsed)
{
    req->result=result;
    portENTER_CRITICAL(&s_lock);
    if(result==ESP_ERR_TIMEOUT)s_stats.timeouts++;
    else if(result!=ESP_OK)s_stats.errors++;
    if(result==ESP_OK) {if(touch)s_stats.touch_done++;else s_stats.aux_done++;}
    if(!touch && elapsed>s_stats.max_aux_us)s_stats.max_aux_us=elapsed;
    portEXIT_CRITICAL(&s_lock);
    /* Last access to req: caller can immediately release its stack storage. */
    xSemaphoreGive(req->done);
}
static void worker(void *arg)
{
    (void)arg;
    request_t *aux=NULL;
    for(;;) {
        if(!aux)xQueueReceive(s_aux,&aux,0);
        int64_t now=esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        bool blocked=s_paused,urgent=s_irq!=s_serviced,down=s_down,initializing=s_initializing;
        int64_t quiet=s_quiet_until;
        portEXIT_CRITICAL(&s_lock);
        bus_choice_t choice=bus_choose(uxQueueMessagesWaiting(s_touch)>0,aux!=NULL,
            urgent,down,initializing,now,quiet,aux ? aux->deadline : 0);
        if(choice==BUS_EXPIRE_AUX){request_t *r=aux;aux=NULL;complete(r,ESP_ERR_TIMEOUT,false,0);continue;}
        request_t *r=NULL;bool touch=false;
        if(xQueueReceive(s_touch,&r,0)==pdTRUE)touch=true;
        else if(aux && (choice==BUS_AUX || blocked)){r=aux;aux=NULL;}
        if (!r)
        {
            TickType_t wait = portMAX_DELAY;
            if (aux)
            {
                int64_t wake_at = aux->deadline;
                if (!urgent && !down && !initializing && quiet > now && quiet < wake_at)
                {
                    wake_at = quiet;
                }
                uint32_t wait_ms = (uint32_t)((wake_at - now + 999) / 1000);
                wait = pdMS_TO_TICKS(wait_ms);
                if (wait < 1)
                {
                    wait = 1;
                }
            }
            /* Producers signal after publishing. A signal before this take is retained. */
            xSemaphoreTake(s_work_ready, wait);
            continue;
        }
        esp_err_t ret=ESP_ERR_TIMEOUT;
        int64_t start=esp_timer_get_time();
        if(blocked)ret=ESP_ERR_INVALID_STATE;
        else if(start<r->deadline && xSemaphoreTake(s_wire,pdMS_TO_TICKS(5))==pdTRUE) {
            portENTER_CRITICAL(&s_lock);
            bool paused=s_paused;
            bool preempt=!touch && (s_irq!=s_serviced || s_down || s_initializing ||
                                   uxQueueMessagesWaiting(s_touch)>0);
            portEXIT_CRITICAL(&s_lock);
            if(preempt && !paused) {xSemaphoreGive(s_wire);aux=r;continue;}
            int64_t remain=r->deadline-esp_timer_get_time();
            int timeout=(int)((remain+999)/1000);
            /* Touch uses its remaining request budget; bound lower-priority transfers. */
            if (!touch && timeout > 5)
            {
                timeout = 5;
            }
            if(paused)ret=ESP_ERR_INVALID_STATE;
            else if(timeout>0) {
                if(r->tx_len && r->rx_len)
                    ret=i2c_master_transmit_receive(r->device->handle,r->tx,r->tx_len,r->rx,r->rx_len,timeout);
                else if(r->tx_len)ret=i2c_master_transmit(r->device->handle,r->tx,r->tx_len,timeout);
                else ret=i2c_master_receive(r->device->handle,r->rx,r->rx_len,timeout);
            }
            xSemaphoreGive(s_wire);
        }
        complete(r,ret,touch,(uint32_t)(esp_timer_get_time()-start));
    }
}
esp_err_t i2c_bus_init(void)
{
    if(s_bus)return ESP_OK;
    s_wire=xSemaphoreCreateMutex();s_touch=xQueueCreate(8,sizeof(request_t*));s_aux=xQueueCreate(8,sizeof(request_t*));
    s_work_ready = xSemaphoreCreateBinary();
    if (!s_wire || !s_touch || !s_aux || !s_work_ready)
    {
        goto fail;
    }
    i2c_master_bus_config_t cfg={.i2c_port=BOARD_I2C_PORT,.sda_io_num=BOARD_I2C_SDA_GPIO,
        .scl_io_num=BOARD_I2C_SCL_GPIO,.clk_source=I2C_CLK_SRC_DEFAULT,.glitch_ignore_cnt=7,
        .flags.enable_internal_pullup=false};
    esp_err_t ret=i2c_new_master_bus(&cfg,&s_bus);
    if(ret!=ESP_OK)goto fail;
    if(xTaskCreate(worker,"i2c_bus",4096,NULL,7,NULL)!=pdPASS) {
        i2c_del_master_bus(s_bus);s_bus=NULL;goto fail;
    }
    return ESP_OK;
fail:
    if (s_work_ready)
    {
        vSemaphoreDelete(s_work_ready);
        s_work_ready = NULL;
    }
    if(s_touch){vQueueDelete(s_touch);s_touch=NULL;}
    if(s_aux){vQueueDelete(s_aux);s_aux=NULL;}
    if(s_wire){vSemaphoreDelete(s_wire);s_wire=NULL;}
    return ESP_FAIL;
}
esp_err_t i2c_bus_add_device(uint8_t address,uint32_t speed,bus_device_t *out)
{
    if(!s_bus || !out || address<0x08 || address>0x77 || speed<10000 || speed>400000)return ESP_ERR_INVALID_ARG;
    if(xSemaphoreTake(s_wire,pdMS_TO_TICKS(100))!=pdTRUE)return ESP_ERR_TIMEOUT;
    esp_err_t ret=ESP_OK;
    for(unsigned i=0;i<s_count;i++)if(s_devices[i].address==address){ret=ESP_ERR_INVALID_STATE;goto done;}
    if(s_count==MAX_DEVICES){ret=ESP_ERR_NO_MEM;goto done;}
    i2c_device_config_t cfg={.device_address=address,.dev_addr_length=I2C_ADDR_BIT_LEN_7,
        .scl_speed_hz=speed,.scl_wait_us=2000};
    ret=i2c_master_bus_add_device(s_bus,&cfg,&s_devices[s_count].handle);
    if(ret==ESP_OK){s_devices[s_count].address=address;*out=&s_devices[s_count++];}
done:
    xSemaphoreGive(s_wire);return ret;
}
static esp_err_t submit(request_t *r,bool touch)
{
    if(!s_bus)return ESP_ERR_INVALID_STATE;
    r->done=xSemaphoreCreateBinary();
    if(!r->done)return ESP_ERR_NO_MEM;
    request_t *ptr=r;
    if(xQueueSend(touch?s_touch:s_aux,&ptr,0)!=pdTRUE){vSemaphoreDelete(r->done);return ESP_ERR_TIMEOUT;}
    xSemaphoreGive(s_work_ready);
    /* Worker expires queued requests, including AUX while touch never becomes idle.
       Never abandon a stack request while the worker still owns its pointers. */
    xSemaphoreTake(r->done,portMAX_DELAY);
    esp_err_t ret=r->result;vSemaphoreDelete(r->done);return ret;
}
esp_err_t i2c_bus_transfer(bus_device_t dev,const uint8_t *tx,size_t nt,uint8_t *rx,size_t nr,uint32_t ms)
{
    if(!dev || (!nt&&!nr) || nt>MAX_BYTES || nr>MAX_BYTES || (nt&&!tx) || (nr&&!rx) || !ms || ms>1000)
        return ESP_ERR_INVALID_ARG;
    request_t r={.device=dev,.tx=tx,.rx=rx,.tx_len=nt,.rx_len=nr,.deadline=esp_timer_get_time()+(int64_t)ms*1000};
    return submit(&r,dev->address==0x15);
}
esp_err_t i2c_bus_pause(void)
{
    if(!s_bus)return ESP_OK;
    portENTER_CRITICAL(&s_lock);s_paused=true;portEXIT_CRITICAL(&s_lock);
    xSemaphoreGive(s_work_ready);
    if(xSemaphoreTake(s_wire,pdMS_TO_TICKS(100))!=pdTRUE) {
        i2c_bus_resume();return ESP_ERR_TIMEOUT;
    }
    xSemaphoreGive(s_wire);return ESP_OK;
}
void i2c_bus_resume(void)
{
    portENTER_CRITICAL(&s_lock);s_paused=false;portEXIT_CRITICAL(&s_lock);
}
