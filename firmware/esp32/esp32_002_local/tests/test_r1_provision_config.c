/* Reuse the unmodified schema-2 NVS simulator; exercise the R1 branch only. */
#define main legacy_config_fixture
#include "test_config_store.c"
#undef main

static void enabled_is(uint8_t expected)
{
    uint8_t enabled=0xff;
    assert(config_store_get_u8("cell_cfg","enabled",&enabled)==ESP_OK && enabled==expected);
}

static snapshot_t store_without_cell_flag(uint32_t revision)
{
    snapshot_t old=current;
    old.revision=revision;
    memset(&old.values[CELL_ENABLED],0,sizeof old.values[CELL_ENABLED]);
    old.crc=crc32(&old,offsetof(snapshot_t,crc));
    put("cfg_store","state",0,&old,sizeof old);
    return old;
}

int main(void)
{
    /* Fresh and raw-import defaults with a positive/negative explicit value. */
    for(int explicit=-1;explicit<=1;explicit++) {
        fresh_identity();
        uint8_t value=(uint8_t)explicit;
        if(explicit>=0)put("cell_cfg","enabled",U8,&value,1);
        assert(config_store_init()==ESP_OK && config_store_revision()==1 && writes==1);
        enabled_is(explicit==0?0:1);
        assert(current.schema==2 && find("vendor_unknown","secret"));
        text_is("wifi_cfg","password","old-password");
        text_is("erp_cfg","token","BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB");
    }
    fresh_identity();assert(config_store_init()==ESP_OK);
    /* A present v2 zero (including one that used to be a v2 default) cannot
     * distinguish explicit choice. Do not infer from absent/stale raw keys. */
    snapshot_t old=current;
    set_number(&old.values[CELL_ENABLED],0,1);
    old.crc=crc32(&old,offsetof(snapshot_t,crc));
    put("cfg_store","state",0,&old,sizeof old);
    for(int raw=-1;raw<=1;raw++) {
        const uint8_t value=(uint8_t)raw;
        if(raw>=0)put("cell_cfg","enabled",U8,&value,1);
        reboot();assert(config_store_init()==ESP_OK && writes==1);
        enabled_is(0);
        assert(!memcmp(&old,&current,sizeof old));
    }
    /* Missing v2 value is patched once, atomically; all other values and
     * rollback-compatible blob layout survive, even when the ACK is lost. */
    for(int injected=0;injected<=3;injected++) {
        fresh_identity();assert(config_store_init()==ESP_OK);
        old=store_without_cell_flag(9);
        reboot();fault=injected;
        assert(config_store_init()==(injected?ESP_FAIL:ESP_OK));
        if(injected) {
            assert_snapshot_error(); assert(config_store_revision()==0);
            assert(config_store_init()==ESP_ERR_INVALID_STATE);
        }
        reboot();assert(config_store_init()==ESP_OK && config_store_revision()==10);
        enabled_is(1);
        assert(writes==(injected==1||injected==2?3:2));
        for(unsigned i=0;i<COUNT;i++)if(i!=CELL_ENABLED)
            assert(!memcmp(&current.values[i],&old.values[i],sizeof(value_t)));
        assert(current.schema==2 && find("vendor_unknown","secret"));
    }
    (void)store_without_cell_flag(UINT32_MAX);
    int previous=writes;
    reboot();assert(config_store_init()==ESP_ERR_INVALID_STATE && writes==previous);
    puts("PASS R1 migration: absent-only default, explicit/ambiguous v2 preserved, schema compatible, atomic lost-ACK reconciliation");
    return 0;
}
