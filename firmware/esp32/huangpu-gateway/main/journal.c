#include "journal.h"
#include "nvs.h"
#include "esp_timer.h"
#include <stdbool.h>
#define CAPACITY 32
typedef struct {uint64_t sequence;int64_t boot_us;uint32_t boot;uint8_t kind,value;uint8_t reserved[6];} entry_t;
typedef struct {uint32_t format,boot;uint64_t next;entry_t entries[CAPACITY];} journal_t;
static journal_t state;
static nvs_handle_t h;
static bool ready;
esp_err_t journal_init(void){
    esp_err_t e=nvs_open("diagnostics",NVS_READWRITE,&h);if(e!=ESP_OK)return e;
    size_t len=sizeof state;e=nvs_get_blob(h,"ring",&state,&len);
    if(e==ESP_ERR_NVS_NOT_FOUND){state=(journal_t){.format=1,.next=1};}
    else if(e!=ESP_OK || len!=sizeof state || state.format!=1 || state.next==0){nvs_close(h);return e==ESP_OK?ESP_ERR_INVALID_STATE:e;}
    state.boot++;e=nvs_set_blob(h,"ring",&state,sizeof state);if(e==ESP_OK)e=nvs_commit(h);
    if(e==ESP_OK)ready=true;else nvs_close(h);return e;
}
esp_err_t journal_record(uint8_t kind,uint8_t value){
    if(!ready)return ESP_ERR_INVALID_STATE;
    journal_t next=state;uint64_t s=next.next++;
    next.entries[(s-1)%CAPACITY]=(entry_t){.sequence=s,.boot_us=esp_timer_get_time(),.boot=next.boot,.kind=kind,.value=value};
    esp_err_t e=nvs_set_blob(h,"ring",&next,sizeof next);if(e==ESP_OK)e=nvs_commit(h);
    if(e==ESP_OK)state=next;
    return e;
}
