#include "i2c_bus.h"
#include "i2c_bus_policy.h"
#include "cst_program_io.h"
#include "board_pins.h"
#include "driver/i2c_master.h"
#include "esp_rom_sys.h"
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
    /* Neither maintenance address accepts raw commands through the ordinary bus API. */
    if (!dev || dev->address == 0x66 || dev->address == 0x6A ||
        (!nt && !nr) || nt > MAX_BYTES || nr > MAX_BYTES ||
        (nt && !tx) || (nr && !rx) || !ms || ms > 1000)
    {
        return ESP_ERR_INVALID_ARG;
    }
    int64_t now = esp_timer_get_time();
    request_t r =
    {
        .device = dev, .tx = tx, .rx = rx, .tx_len = nt, .rx_len = nr,
        .deadline = now + (int64_t)ms * 1000
    };
    esp_err_t rc = submit(&r, dev->address == 0x15);
    return rc;
}

esp_err_t i2c_bus_cst_rate(bus_device_t app, bool write, uint8_t ms, uint8_t status[8])
{
    if (!app || app->address != 0x15 || !status)
    {
        return ESP_ERR_INVALID_ARG;
    }
    /* F4B1 encodes each nibble as a separate register index. */
    const uint8_t frame[] =
    {
        0xE8, (uint8_t)(0x80U | (ms >> 4)), (uint8_t)(0x90U | (ms & 15U)), 0xE0
    };
    for (unsigned i = write ? 0 : 3; i < 4; ++i)
    {
        uint8_t *rx = i == 3 ? status : NULL;
        size_t length = i == 3 ? 8 : 0;
        esp_err_t rc = i2c_bus_transfer(app, &frame[i], 1, rx, length, 30);
        if (rc != ESP_OK)
        {
            return rc;
        }
    }
    return ESP_OK;
}

/* Only used by the serialized updater while the regular reader is parked.
 * Reuse the touch queue. AUX traffic can stall on an unserviced touch IRQ
 * and its 5 ms cap cannot carry 512 bytes at 100 kHz. */
static esp_err_t cst_maintenance(bus_device_t dev, const uint8_t *tx, size_t nt,
                                 uint8_t *rx, size_t nr, unsigned timeout_us)
{
    int64_t now = esp_timer_get_time();
    request_t req =
    {
        .device = dev, .tx = tx, .rx = rx, .tx_len = nt, .rx_len = nr,
        .deadline = now + timeout_us
    };
    esp_err_t rc = submit(&req, true);
    return rc;
}

esp_err_t i2c_bus_cst_read_code(bus_device_t factory, uint8_t *code, size_t length)
{
    if (!factory || factory->address != 0x66 || !code || length != CST_CODE_BYTES)
    {
        return ESP_ERR_INVALID_ARG;
    }
    const uint8_t enter[] = {0, 0xCA, 0xA5, 3};
    esp_err_t rc = cst_maintenance(factory, enter, sizeof(enter), NULL, 0, 30000);
    if (rc != ESP_OK)
    {
        return rc;
    }
    esp_rom_delay_us(200);
    /* Selector 02 reads CODE. The address write and receive each need STOP.
     * Keep the on-wire buffer on the stack even if code is in PSRAM. */
    uint8_t block[CST_PROGRAM_PAGE_BYTES];
    for (size_t offset = 0; offset < length; offset += sizeof(block))
    {
        const uint8_t select[] = {0, (uint8_t)(offset >> 8), (uint8_t)offset, 2};
        rc = cst_maintenance(factory, select, sizeof(select), NULL, 0, 30000);
        if (rc != ESP_OK)
        {
            return rc;
        }
        rc = cst_maintenance(factory, NULL, 0, block, sizeof(block), 150000);
        if (rc != ESP_OK)
        {
            return rc;
        }
        for (size_t i = 0; i < sizeof(block); ++i)
        {
            code[offset + i] = block[i];
        }
    }
    return ESP_OK;
}

static int cst_boot_transfer(void *ctx, const uint8_t *tx, size_t nt, uint8_t *rx, size_t nr)
{
    bus_device_t loader = ctx;
    if (!loader || loader->address != 0x6A || !tx || nt < 2 || nt > 2 + CST_PROGRAM_PAGE_BYTES ||
        tx[0] != 0xA0 || nr > CST_PROGRAM_PAGE_BYTES || (nr && (!rx || nt != 2)))
    {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t rc = cst_maintenance(loader, tx, nt, rx, nr, 150000);
    return rc;
}

static void cst_boot_delay(void *ctx, uint32_t ms)
{
    (void)ctx;
    if (ms < 10)
    {
        esp_rom_delay_us(ms * 1000U);
    }
    else
    {
        TickType_t ticks = pdMS_TO_TICKS(ms);
        vTaskDelay(ticks + 1);
    }
}

int i2c_bus_cst_program(bus_device_t loader, const uint8_t *image, size_t length,
                        cst_program_result_t *out)
{
    if (!out)
    {
        return CST_PROGRAM_ERR_INPUT;
    }
    if (!loader || loader->address != 0x6A)
    {
        *out = (cst_program_result_t){0};
        return CST_PROGRAM_ERR_INPUT;
    }
    const cst_program_io_t io = {.ctx = loader, .xfer = cst_boot_transfer, .delay_ms = cst_boot_delay};
    int rc = cst_program_app(&io, image, length, out);
    return rc;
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
