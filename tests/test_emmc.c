/* EXT_CSD byte layout and optional fields from the ARM qualification sample. */
#include "internal.h"

#include <assert.h>
#include <string.h>

/* The decoder uses no clock. Satisfy the collector's private link dependency. */
int64_t ds_monotonic_ms(void)
{
    return -1;
}

int main(void)
{
    uint8_t raw[512] = {
        [185] = 2, [192] = 8, [196] = 0x57, [213] = 0x60, [214] = 0x8f, [215] = 0x0e,
        [254] = 4, [267] = 1, [268] = 11, [269] = 0
    };
    ds_emmc card = {0};
    ds_emmc_decode_ext_csd(raw, &card);
    assert(card.available & DS_EMMC_EXT_CSD_REV);
    assert(card.ext_csd_rev == 8);
    assert(card.ext_csd_device_type == 0x57 && card.ext_csd_hs_timing == 2);
    assert((card.available & (DS_EMMC_PRE_EOL | DS_EMMC_LIFE_A | DS_EMMC_LIFE_B)) ==
           (DS_EMMC_PRE_EOL | DS_EMMC_LIFE_A | DS_EMMC_LIFE_B));
    assert(card.pre_eol == 1 && card.life_a == 11 && card.life_b == 0);
    assert(card.available & DS_EMMC_SEC_COUNT);
    assert(card.ext_csd_sectors == UINT64_C(244277248));
    assert(strcmp(card.firmware_hex, "0400000000000000") == 0);
    assert(strcmp(card.vendor_health_hex,
                  "0000000000000000000000000000000000000000000000000000000000000000") == 0);

    raw[192] = 6;
    card = (ds_emmc){0};
    ds_emmc_decode_ext_csd(raw, &card);
    assert(card.available & DS_EMMC_EXT_CSD_REV);
    assert((card.available & (DS_EMMC_PRE_EOL | DS_EMMC_LIFE_A | DS_EMMC_LIFE_B)) == 0);
    return 0;
}
