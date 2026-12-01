#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "iis3dwb.h"
#include "driver/gpio.h"
#include "freertos/task.h"
#include "soc/efuse_defs.h"

struct host_spi_device { uint8_t regs[128]; } devices[2];
static unsigned added, removed, freed, transactions;
static bool fail_bus, fail_add, fail_transfer, wrong_id, stuck_reset;
static uint32_t package_id=EFUSE_RD_CHIP_VER_PKG_ESP32PICOV302;
static spi_device_handle_t reserved_device;
static int64_t now_us;
int64_t esp_timer_get_time(void) { return now_us++; }
uint32_t esp_efuse_get_pkg_ver(void) { return package_id; }
static iis3dwb_pins_t pins(void) { return (iis3dwb_pins_t){5,19,21,33,27,true}; }
esp_err_t gpio_config(const gpio_config_t *c)
{ assert(c->mode==GPIO_MODE_OUTPUT && c->pin_bit_mask); return ESP_OK; }
esp_err_t gpio_set_level(int pin, unsigned level)
{ assert((pin==33 || pin==27) && level==1); return ESP_OK; }
void vTaskDelay(TickType_t t) { assert(t==10 || t==200); }
esp_err_t spi_bus_initialize(spi_host_device_t host, const spi_bus_config_t *c, int dma)
{
    assert(host==SPI2_HOST && dma==SPI_DMA_DISABLED);
    assert(c->sclk_io_num==5 && c->mosi_io_num==19 && c->miso_io_num==21);
    assert(c->quadwp_io_num==-1 && c->quadhd_io_num==-1);
    return fail_bus ? ESP_FAIL : ESP_OK;
}
esp_err_t spi_bus_free(spi_host_device_t h) { assert(h==SPI2_HOST); ++freed; return ESP_OK; }
esp_err_t spi_bus_add_device(spi_host_device_t h, const spi_device_interface_config_t *c, spi_device_handle_t *out)
{
    assert(h==SPI2_HOST && c->clock_speed_hz==1000000 && c->mode==0 && c->command_bits==8);
    assert(c->spics_io_num==(added ? 27 : 33) && c->queue_size==1);
    if (added==1 && fail_add) return ESP_FAIL;
    assert(added<2); *out=&devices[added++];
    memset((*out)->regs,0,128); (*out)->regs[0xf]=wrong_id ? 0 : 0x7b;
    return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t d)
{ assert(d==&devices[0] || d==&devices[1]); ++removed; return ESP_OK; }
esp_err_t spi_device_acquire_bus(spi_device_handle_t d, uint32_t ticks)
{ assert(!reserved_device && d && ticks==portMAX_DELAY); reserved_device=d; return ESP_OK; }
void spi_device_release_bus(spi_device_handle_t d)
{ assert(reserved_device==d); reserved_device=NULL; }
esp_err_t spi_device_polling_transmit(spi_device_handle_t d, spi_transaction_t *t)
{
    assert(d); ++transactions;
    assert(!reserved_device || reserved_device==d);
    if (fail_transfer) return ESP_FAIL;
    unsigned reg=t->cmd&0x7f;
    if (t->cmd&0x80) {
        assert(t->rx_buffer && (t->length==8 || t->length==48));
        memcpy(t->rx_buffer,d->regs+reg,t->length/8);
    } else {
        assert(t->flags==SPI_TRANS_USE_TXDATA && t->length==8);
        d->regs[reg]=t->tx_data[0];
        if(reg==0x12 && (t->tx_data[0]&1) && !stuck_reset) d->regs[reg]=4;
    }
    return ESP_OK;
}
static void reset(void)
{
    assert(!reserved_device);
    added=removed=freed=transactions=0;
    fail_bus=fail_add=fail_transfer=wrong_id=stuck_reset=false;
}
static void pin_tests(void)
{
    iis3dwb_pins_t p=pins(), changed;
    assert(iis3dwb_validate_pins(&p)==ESP_OK);
    const int bad[]={-1,0,1,2,3,6,9,10,11,12,13,16,17,18,23,24,28,29,30,31,35,38,40};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);++i) {
        changed=p; changed.sck=bad[i]; assert(iis3dwb_validate_pins(&changed)==ESP_ERR_INVALID_ARG);
        changed=p; changed.miso=bad[i]; assert(iis3dwb_validate_pins(&changed)==ESP_ERR_INVALID_ARG);
        changed=p; changed.reference_cs=bad[i]; assert(iis3dwb_validate_pins(&changed)==ESP_ERR_INVALID_ARG);
    }
    for(unsigned i=0;i<5;++i) for(unsigned j=0;j<i;++j) {
        changed=p;
        int *fields[]={&changed.sck,&changed.mosi,&changed.miso,&changed.pipe_cs,&changed.reference_cs};
        *fields[i]=*fields[j]; assert(iis3dwb_validate_pins(&changed)==ESP_ERR_INVALID_ARG);
    }
    changed=p; changed.miso=34; assert(iis3dwb_validate_pins(&changed)==ESP_OK);
    changed=p; changed.pipe_cs=34; assert(iis3dwb_validate_pins(&changed)==ESP_ERR_INVALID_ARG);
    changed=p; changed.sck=7; changed.mosi=8; assert(iis3dwb_validate_pins(&changed)==ESP_OK);
    package_id=0; assert(iis3dwb_validate_pins(&changed)==ESP_ERR_INVALID_ARG);
    package_id=EFUSE_RD_CHIP_VER_PKG_ESP32PICOV302;
    changed=p; changed.dual=false; changed.reference_cs=-1;
    assert(iis3dwb_validate_pins(&changed)==ESP_OK);
    assert(iis3dwb_validate_pins(NULL)==ESP_ERR_INVALID_ARG);
    puts("PASS: SPI pin directions, Feather exposed pins, all overlaps, dual CS and package-aware protection");
}
static void register_tests(void)
{
    reset(); iis3dwb_pins_t p=pins(); iis3dwb_bus_t bus={0};
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_OK && added==2 && bus.initialized);
    assert(devices[0].regs[0x10]==0xa2 && devices[1].regs[0x17]==0x40);
    assert(iis3dwb_check(bus.pipe)==ESP_OK && iis3dwb_check(bus.reference)==ESP_OK);
    devices[0].regs[0x17]=0; assert(iis3dwb_check(bus.pipe)==ESP_ERR_INVALID_RESPONSE);
    devices[0].regs[0x17]=0x40;
    float xyz[3]={9,9,9}; devices[0].regs[0x1e]=1;
    const int16_t values[]={1000,-2000,3000};
    for(unsigned a=0;a<3;++a) {
        devices[0].regs[0x28+a*2]=(uint8_t)values[a];
        devices[0].regs[0x29+a*2]=(uint8_t)((uint16_t)values[a]>>8);
    }
    assert(iis3dwb_read(bus.pipe,xyz)==ESP_OK);
    for(unsigned a=0;a<3;++a) assert(fabsf(xyz[a]-values[a]*.000061f)<1e-7f);
    devices[0].regs[0x1e]=0; assert(iis3dwb_read(bus.pipe,xyz)==ESP_ERR_NOT_FINISHED);
    devices[0].regs[0x1e]=0xff; assert(iis3dwb_read(bus.pipe,xyz)==ESP_ERR_INVALID_RESPONSE);
    devices[0].regs[0x1e]=1; devices[0].regs[0x28]=0xff; devices[0].regs[0x29]=0x7f;
    assert(iis3dwb_read(bus.pipe,xyz)==ESP_ERR_INVALID_SIZE);
    fail_transfer=true; assert(iis3dwb_read(bus.pipe,xyz)==ESP_FAIL);
    fail_transfer=false;
    assert(!reserved_device);
    devices[1].regs[0x1e]=1;
    assert(iis3dwb_read(bus.reference,xyz)==ESP_OK && !reserved_device);
    iis3dwb_close(&bus); assert(removed==2 && freed==1 && !bus.initialized && !bus.pipe && !bus.reference);
    puts("PASS: real driver SPI protocol, WHO/config readback, signed XYZ conversion and stale/floating/clipped data rejection");
}
static void failure_tests(void)
{
    iis3dwb_pins_t p=pins(); iis3dwb_bus_t bus={0};
    reset(); fail_bus=true;
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_FAIL && !bus.initialized && freed==0);
    reset(); fail_add=true;
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_FAIL && removed==1 && freed==1 && !bus.initialized);
    reset(); wrong_id=true;
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_ERR_INVALID_RESPONSE && removed==2 && freed==1);
    reset(); stuck_reset=true;
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_ERR_TIMEOUT && removed==2 && freed==1);
    reset(); p.dual=false;
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_OK && added==1 && !bus.reference);
    iis3dwb_close(&bus);
    assert(iis3dwb_open(&bus,&p,999999)==ESP_ERR_INVALID_ARG);
    assert(iis3dwb_open(&bus,&p,10000001)==ESP_ERR_INVALID_ARG);
    puts("PASS: SPI bus/device failures, wrong identity, bounded reset timeout, cleanup and single-sensor initialization");
}
static void timing_tests(void)
{
    reset(); iis3dwb_pins_t p=pins(); iis3dwb_bus_t bus={0};
    iis3dwb_set_timing_enabled(true);
    assert(iis3dwb_open(&bus,&p,1000000)==ESP_OK);
    acquisition_metric_t m=iis3dwb_transaction_timing();
    assert(m.count==transactions && m.max_us==1 && m.sum_us==transactions);
    iis3dwb_close(&bus);
    iis3dwb_set_timing_enabled(false);
    assert(iis3dwb_transaction_timing().count==0);
    puts("PASS: polling transaction duration instrumentation and optional collection");
}
int main(void) { pin_tests(); register_tests(); failure_tests(); timing_tests(); puts("All 4 IIS3DWB groups passed."); return 0; }
