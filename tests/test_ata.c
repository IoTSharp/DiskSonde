/* ATA wire fixtures exercise the private parsers without block devices. */
#include "../src/ata.c"

#include <assert.h>

static void finish_checksum(uint8_t *page)
{
    page[ATA_SECTOR_SIZE - 1] = 0;
    for (unsigned i = 0; i + 1U < ATA_SECTOR_SIZE; ++i) {
        unsigned checksum = page[ATA_SECTOR_SIZE - 1];

        page[ATA_SECTOR_SIZE - 1] = (uint8_t)(checksum - page[i]);
    }
}

static void test_smart_attributes(void)
{
    uint8_t page[ATA_SECTOR_SIZE] = {
        [0] = 1,
        [2] = 5, [7] = 0x11, [12] = 0x22,
        [14] = 9, [19] = 5,
        [26] = 179, [31] = 4,
        [38] = 183, [43] = 6,
        [50] = 187, [55] = 7,
        [62] = 194, [67] = 33, [69] = 50,
        [74] = 197,
        [86] = 198, [91] = 9,
        [98] = 199, [103] = 0xff, [104] = 1
    };
    ds_disk disk = { .model = "Samsung SSD 870 EVO 1TB" };

    finish_checksum(page);
    assert(ata_parse_attributes(page, &disk) == 0);
    assert(disk.available ==
           (DS_DISK_REALLOCATED | DS_DISK_POWER_HOURS | DS_DISK_RESERVED_USED |
            DS_DISK_RUNTIME_BAD | DS_DISK_UNCORRECTABLE | DS_DISK_TEMPERATURE |
            DS_DISK_PENDING | DS_DISK_OFFLINE_UNCORRECTABLE | DS_DISK_CRC));
    assert(disk.reallocated == UINT64_C(0x220000000011));
    assert(disk.power_hours == 5);
    assert(disk.reserved_used == 4);
    assert(disk.runtime_bad == 6);
    assert(disk.uncorrectable == 7);
    assert(disk.temperature_c == 33);
    assert(disk.pending == 0);
    assert(disk.offline_uncorrectable == 9);
    assert(disk.crc == 511);

    disk = (ds_disk){ .model = "Other SATA disk" };
    assert(ata_parse_attributes(page, &disk) == 0);
    assert((disk.available & (DS_DISK_RESERVED_USED | DS_DISK_RUNTIME_BAD)) == 0);
    assert(disk.crc == 511);

    disk = (ds_disk){0};
    page[12]++;
    assert(ata_parse_attributes(page, &disk) == EBADMSG);
    assert(disk.available == 0);
}

static void test_identify(void)
{
    static const uint32_t expected_speeds[] = { 1500, 3000, 6000 };
    static const char model[] = "SAMSUNG MZ7WD120HAFV-00003";
    uint8_t page[ATA_SECTOR_SIZE] = { [510] = 0xa5 };
    ds_disk disk = {0};

    for (unsigned i = 0; i + 1U < sizeof(model); ++i)
        page[ATA_MODEL_OFFSET + (i ^ 1U)] = (uint8_t)model[i];
    for (unsigned i = 0; i < sizeof(expected_speeds) / sizeof(expected_speeds[0]); ++i) {
        disk = (ds_disk){0};
        page[ATA_SATA_FEATURES_OFFSET] = (uint8_t)((i + 1U) << 1U);
        finish_checksum(page);
        ata_parse_identify(page, &disk);
        assert(disk.available == DS_DISK_LINK_SPEED);
        assert(disk.link_speed_mbps == expected_speeds[i]);
        assert(strncasecmp(disk.model, model, sizeof(model)) == 0);
        assert(ata_is_samsung_ssd(disk.model));
    }

    disk = (ds_disk){0};
    page[ATA_SATA_FEATURES_OFFSET] = 0x07; /* Bit 0 invalidates the sense word. */
    finish_checksum(page);
    ata_parse_identify(page, &disk);
    assert(disk.available == 0);

    disk = (ds_disk){0};
    page[ATA_SATA_FEATURES_OFFSET] = 0x08; /* Speed code 4 is reserved. */
    finish_checksum(page);
    ata_parse_identify(page, &disk);
    assert(disk.available == 0);

    disk = (ds_disk){0};
    page[ATA_SATA_FEATURES_OFFSET] = 0x06; /* The checksum remains stale. */
    ata_parse_identify(page, &disk);
    assert(disk.available == 0 && disk.model[0] == '\0');
}

static void test_ata_return_sense(void)
{
    uint8_t descriptor[] = {
        0x72, 0x01, 0x00, 0x1d, 0x00, 0x00, 0x00, 16,
        0x03, 0x00,
        0x09, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x4f, 0x00, 0xc2, 0x00, 0x50
    };
    const uint8_t fixed[] = {
        0xf0, 0x00, 0x01, 0x00, 0x50, 0x00, 0x00, 10,
        0x00, 0x00, 0xf4, 0x2c, 0x00, 0x1d, 0x00, 0x00, 0x00, 0x00
    };
    const uint8_t unsupported[] = {0x72, 0x05, 0x20, 0x00, 0x00, 0x00, 0x00, 0};
    struct ata_registers registers = {0};

    assert(sat_ata_registers(descriptor, sizeof(descriptor), &registers) == 0);
    assert(registers.lba_mid == 0x4f && registers.lba_high == 0xc2);
    assert(sat_ata_registers(fixed, sizeof(fixed), &registers) == 0);
    assert(registers.lba_mid == 0xf4 && registers.lba_high == 0x2c);
    assert(sat_ata_registers(unsupported, sizeof(unsupported), &registers) == EOPNOTSUPP);
    assert(sat_ata_registers(descriptor, sizeof(descriptor) - 1, &registers) == EIO);
    descriptor[13] = 0x04;
    descriptor[23] = 0x51;
    assert(sat_ata_registers(descriptor, sizeof(descriptor), &registers) == EOPNOTSUPP);
}

static void test_phy_events(void)
{
    uint8_t page[ATA_SECTOR_SIZE] = {
        [4] = 0x01, [5] = 0x10, [6] = 0x34, [7] = 0x12,
        [8] = 0x0a, [9] = 0x20, [10] = 0xff, [13] = 0x20
    };
    ds_disk disk = {0};

    finish_checksum(page);
    ata_parse_phy_log(page, &disk);
    assert(disk.available == (DS_DISK_ATA_PHY_ICRC | DS_DISK_ATA_PHY_COMRESET));
    assert(disk.ata_phy_icrc == UINT64_C(0x1234));
    assert(disk.ata_phy_comreset == UINT64_C(0x200000ff));

    disk = (ds_disk){0};
    page[9] = 0x70;
    finish_checksum(page);
    ata_parse_phy_log(page, &disk);
    assert(disk.available == 0);
}

int main(void)
{
    test_smart_attributes();
    test_identify();
    test_ata_return_sense();
    test_phy_events();
    return 0;
}
