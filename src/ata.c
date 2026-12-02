#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <strings.h>
#include <scsi/sg.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum {
    ATA_SECTOR_SIZE = 512,
    ATA_CMD_SMART = 0xb0,
    ATA_CMD_IDENTIFY = 0xec,
    ATA_CMD_READ_LOG_EXT = 0x2f,
    ATA_SMART_READ_DATA = 0xd0,
    ATA_SMART_READ_LOG = 0xd5,
    ATA_SMART_RETURN_STATUS = 0xda,
    ATA_SMART_ERROR_LOG = 0x01,
    ATA_SATA_PHY_LOG = 0x11,
    ATA_SMART_ATTR_START = 2,
    ATA_SMART_ATTR_SIZE = 12,
    ATA_SMART_ATTR_COUNT = 30,
    ATA_SMART_ERROR_COUNT_OFFSET = 452,
    ATA_MODEL_OFFSET = 54,
    ATA_MODEL_LENGTH = 40,
    ATA_SATA_FEATURES_OFFSET = 77 * 2,
    SAT_PASSTHROUGH_16 = 0x85,
    SAT_PROTO_NON_DATA = 3 << 1,
    SAT_PROTO_PIO_DATA_IN = 4 << 1,
    SAT_EXTEND = 0x01,
    SAT_CK_COND = 0x20,
    SAT_T_DIR_FROM_DEVICE = 0x08,
    SAT_BYT_BLOK = 0x04,
    SAT_T_LENGTH_SECTOR_COUNT = 0x02,
    SAT_ATA_RETURN_DESCRIPTOR = 0x09
};

struct ata_request {
    uint8_t command;
    uint8_t feature;
    uint8_t log_address;
    bool extend;
};

struct ata_registers {
    uint8_t status;
    uint8_t error;
    uint8_t lba_mid;
    uint8_t lba_high;
};

static int ata_monotonic_ms(uint64_t *milliseconds)
{
    struct timespec now;

    if (clock_gettime(CLOCK_MONOTONIC, &now) == -1)
        return errno;
    *milliseconds = (uint64_t)now.tv_sec * 1000U + (uint64_t)now.tv_nsec / 1000000U;
    return 0;
}

static uint64_t ata_le(const uint8_t *value, unsigned length)
{
    uint64_t result = 0;

    for (unsigned i = 0; i < length; ++i)
        result |= (uint64_t)value[i] << (8U * i);
    return result;
}

static bool ata_checksum_ok(const uint8_t *page)
{
    uint8_t checksum = 0;

    for (unsigned i = 0; i < ATA_SECTOR_SIZE; ++i)
        checksum = (uint8_t)(checksum + page[i]);
    return checksum == 0;
}

static int sat_ata_registers(const uint8_t *sense, unsigned length,
                             struct ata_registers *registers)
{
    unsigned response;
    unsigned key;
    unsigned asc;
    unsigned ascq;
    bool have_registers = false;

    if (length < 8)
        return EIO;
    response = sense[0] & 0x7fU;
    if (length > 8U + sense[7])
        length = 8U + sense[7];

    if (response == 0x72U) {
        key = sense[1] & 0x0fU;
        asc = sense[2];
        ascq = sense[3];
        for (unsigned i = 8; i + 2U <= length; i += 2U + sense[i + 1U]) {
            unsigned descriptor_length = 2U + sense[i + 1U];

            if (descriptor_length > length - i)
                return EIO;
            if (sense[i] == SAT_ATA_RETURN_DESCRIPTOR && descriptor_length >= 14U) {
                registers->error = sense[i + 3U];
                registers->lba_mid = sense[i + 9U];
                registers->lba_high = sense[i + 11U];
                registers->status = sense[i + 13U];
                have_registers = true;
                break;
            }
        }
    } else if (response == 0x70U && length >= 14U) {
        key = sense[2] & 0x0fU;
        asc = sense[12];
        ascq = sense[13];

        /* SAT-2 encodes output registers in fixed sense with ASC/ASCQ 00/1d. */
        if (asc == 0 && ascq == 0x1dU) {
            registers->error = sense[3];
            registers->status = sense[4];
            registers->lba_mid = sense[10];
            registers->lba_high = sense[11];
            have_registers = true;
        }
    } else {
        return EIO;
    }

    if (key == 5U && (asc == 0x20U || asc == 0x24U))
        return EOPNOTSUPP;
    if (!have_registers)
        return (key <= 1U) ? ENODATA : EIO;
    if ((registers->status & 0xa9U) != 0) {
        /* A clean ABRT is also how a drive rejects unsupported SMART commands. */
        if ((registers->status & 0xa9U) == 1U && registers->error == 0x04U)
            return EOPNOTSUPP;
        return EIO;
    }
    return (key <= 1U) ? 0 : EIO;
}

static int ata_execute(int fd, const struct ata_request *request, uint8_t *page,
                       struct ata_registers *output, uint64_t deadline)
{
    struct ata_registers registers;
    uint64_t now = 0;
    bool data_in = page != NULL;
    uint8_t cdb[16] = {
        [0] = SAT_PASSTHROUGH_16,
        [1] = data_in ? SAT_PROTO_PIO_DATA_IN : SAT_PROTO_NON_DATA,
        [2] = data_in ? SAT_T_DIR_FROM_DEVICE | SAT_BYT_BLOK | SAT_T_LENGTH_SECTOR_COUNT
                      : SAT_CK_COND,
        [4] = request->feature,
        [6] = data_in ? 1U : 0U,
        [8] = request->log_address,
        [14] = request->command
    };
    uint8_t sense[64] = {0};
    sg_io_hdr_t io = {
        .interface_id = 'S',
        .dxfer_direction = data_in ? SG_DXFER_FROM_DEV : SG_DXFER_NONE,
        .cmd_len = sizeof(cdb),
        .mx_sb_len = sizeof(sense),
        .dxfer_len = data_in ? ATA_SECTOR_SIZE : 0U,
        .dxferp = page,
        .cmdp = cdb,
        .sbp = sense
    };
    int error = ata_monotonic_ms(&now);
    unsigned driver_status;

    if (error != 0)
        return error;
    if (now >= deadline)
        return ETIMEDOUT;
    io.timeout = (unsigned int)(deadline - now);

    if (request->extend)
        cdb[1] |= SAT_EXTEND;
    if (request->command == ATA_CMD_SMART) {
        cdb[10] = 0x4f;
        cdb[12] = 0xc2;
    }

    if (ioctl(fd, SG_IO, &io) == -1)
        return errno;

    /* Linux reports command timeout as DID_TIME_OUT or DRIVER_TIMEOUT. */
    driver_status = io.driver_status & 0x0fU;
    if (io.host_status == 0x03U || driver_status == 0x06U)
        return ETIMEDOUT;
    if (io.host_status != 0)
        return EIO;

    if (io.status == 0 && driver_status == 0) {
        if (output != NULL)
            return ENODATA;
    } else if (io.status == 0x02U && (driver_status == 0 || driver_status == 0x08U)) {
        unsigned sense_length = io.sb_len_wr;

        if (sense_length > sizeof(sense))
            sense_length = sizeof(sense);
        error = sat_ata_registers(sense, sense_length, &registers);
        if (error != 0)
            return error;
        if (output != NULL)
            *output = registers;
    } else {
        return EIO;
    }

    return (data_in && io.resid != 0) ? EIO : 0;
}

static bool ata_is_samsung_ssd(const char *model)
{
    return strncasecmp(model, "Samsung SSD ", sizeof("Samsung SSD ") - 1U) == 0 ||
           strncasecmp(model, "Samsung 470 Series SSD", sizeof("Samsung 470 Series SSD") - 1U) == 0 ||
           strncasecmp(model, "Samsung MZ7", sizeof("Samsung MZ7") - 1U) == 0 ||
           strncasecmp(model, "Samsung MZM", sizeof("Samsung MZM") - 1U) == 0;
}

static int ata_parse_attributes(const uint8_t *page, ds_disk *disk)
{
    uint64_t revision = ata_le(page, 2);
    bool samsung_ssd = ata_is_samsung_ssd(disk->model);

    if (!ata_checksum_ok(page) || revision == 0 || revision == UINT16_MAX)
        return EBADMSG;

    /* SMART attribute IDs and raw formats are vendor-specific. Samsung SATA
     * SSDs use 179 for reserved blocks used and 183 for runtime bad blocks.
     * Other drives use 183 for values such as SATA downshift count. */
    struct {
        uint8_t id;
        uint64_t flag;
        uint64_t *value;
        bool samsung_only;
    } counters[] = {
        { 5, DS_DISK_REALLOCATED, &disk->reallocated, false },
        { 9, DS_DISK_POWER_HOURS, &disk->power_hours, false },
        { 179, DS_DISK_RESERVED_USED, &disk->reserved_used, true },
        { 183, DS_DISK_RUNTIME_BAD, &disk->runtime_bad, true },
        { 187, DS_DISK_UNCORRECTABLE, &disk->uncorrectable, false },
        { 197, DS_DISK_PENDING, &disk->pending, false },
        { 198, DS_DISK_OFFLINE_UNCORRECTABLE, &disk->offline_uncorrectable, false },
        { 199, DS_DISK_CRC, &disk->crc, false }
    };

    for (unsigned i = 0; i < ATA_SMART_ATTR_COUNT; ++i) {
        const uint8_t *record = page + ATA_SMART_ATTR_START + i * ATA_SMART_ATTR_SIZE;

        if (record[0] == 194U) {
            disk->temperature_c = record[5];
            disk->available |= DS_DISK_TEMPERATURE;
            continue;
        }
        for (unsigned j = 0; j < sizeof(counters) / sizeof(counters[0]); ++j) {
            if (record[0] == counters[j].id && (samsung_ssd || !counters[j].samsung_only)) {
                *counters[j].value = ata_le(record + 5, 6);
                disk->available |= counters[j].flag;
                break;
            }
        }
    }
    return 0;
}

static void ata_read_health(int fd, ds_disk *disk, uint64_t deadline)
{
    const struct ata_request request = { ATA_CMD_SMART, ATA_SMART_RETURN_STATUS, 0, false };
    struct ata_registers registers;

    if (ata_execute(fd, &request, NULL, &registers, deadline) != 0)
        return;
    if (registers.lba_mid == 0x4fU && registers.lba_high == 0xc2U)
        disk->smart_health = DS_HEALTH_PASS;
    else if (registers.lba_mid == 0xf4U && registers.lba_high == 0x2cU)
        disk->smart_health = DS_HEALTH_FAIL;
}

static void ata_parse_identify(const uint8_t *page, ds_disk *disk)
{
    unsigned sata_features = (unsigned)ata_le(page + ATA_SATA_FEATURES_OFFSET, 2);
    unsigned speed_code = (sata_features >> 1U) & 7U;
    const uint32_t speeds_mbps[] = { 0, 1500, 3000, 6000 };
    unsigned first = 0;
    unsigned length = ATA_MODEL_LENGTH;
    char model[ATA_MODEL_LENGTH];

    if (page[510] == 0xa5U && !ata_checksum_ok(page))
        return;

    /* Word 77 bit 0 marks an invalid SATA capabilities word. Bits 3:1
     * report the negotiated speed. Zero and reserved codes mean unknown. */
    if ((sata_features & 1U) == 0 && speed_code > 0 &&
        speed_code < sizeof(speeds_mbps) / sizeof(speeds_mbps[0])) {
        disk->link_speed_mbps = speeds_mbps[speed_code];
        disk->available |= DS_DISK_LINK_SPEED;
    }

    for (unsigned i = 0; i < ATA_MODEL_LENGTH; ++i) {
        uint8_t byte = page[ATA_MODEL_OFFSET + (i ^ 1U)];

        model[i] = (byte >= 0x20U && byte <= 0x7eU) ? (char)byte : ' ';
    }
    for (; first < length && model[first] == ' '; ++first)
        ;
    for (; length > first && model[length - 1U] == ' '; --length)
        ;

    for (unsigned i = 0; i < length - first && i + 1U < sizeof(disk->model); ++i) {
        disk->model[i] = model[first + i];
        disk->model[i + 1U] = '\0';
    }
}

static void ata_read_identify(int fd, ds_disk *disk, uint64_t deadline)
{
    const struct ata_request request = { ATA_CMD_IDENTIFY, 0, 0, false };
    uint8_t page[ATA_SECTOR_SIZE] = {0};

    if (ata_execute(fd, &request, page, NULL, deadline) == 0)
        ata_parse_identify(page, disk);
}

static void ata_read_smart_error_log(int fd, ds_disk *disk, uint64_t deadline)
{
    const struct ata_request request = { ATA_CMD_SMART, ATA_SMART_READ_LOG, ATA_SMART_ERROR_LOG, false };
    uint8_t page[ATA_SECTOR_SIZE] = {0};

    if (ata_execute(fd, &request, page, NULL, deadline) == 0 &&
        page[0] == 1U && ata_checksum_ok(page)) {
        disk->ata_error_log = ata_le(page + ATA_SMART_ERROR_COUNT_OFFSET, 2);
        disk->available |= DS_DISK_ATA_ERROR_LOG;
    }
}

static void ata_parse_phy_log(const uint8_t *page, ds_disk *disk)
{
    uint64_t available = 0;
    uint64_t icrc = 0;
    uint64_t comreset = 0;

    if (!ata_checksum_ok(page))
        return;

    /* The upper bits encode the counter width in 16-bit words. Byte 511 is
     * the checksum and the 0 counter ID terminates the entries. */
    for (unsigned i = 4; i + 2U < ATA_SECTOR_SIZE; ) {
        unsigned descriptor = (unsigned)ata_le(page + i, 2);
        unsigned id = descriptor & 0x8fffU;
        unsigned width = 2U * ((descriptor >> 12U) & 7U);

        if (id == 0)
            break;
        i += 2U;
        if (width == 0 || width > 8U || i + width >= ATA_SECTOR_SIZE)
            return;
        if (id == 0x001U) {
            icrc = ata_le(page + i, width);
            available |= DS_DISK_ATA_PHY_ICRC;
        } else if (id == 0x00aU) {
            comreset = ata_le(page + i, width);
            available |= DS_DISK_ATA_PHY_COMRESET;
        }
        i += width;
    }

    disk->ata_phy_icrc = icrc;
    disk->ata_phy_comreset = comreset;
    disk->available |= available;
}

static void ata_read_phy_log(int fd, ds_disk *disk, uint64_t deadline)
{
    const struct ata_request request = { ATA_CMD_READ_LOG_EXT, 0, ATA_SATA_PHY_LOG, true };
    uint8_t page[ATA_SECTOR_SIZE] = {0};

    if (ata_execute(fd, &request, page, NULL, deadline) == 0)
        ata_parse_phy_log(page, disk);
}

void ds_collect_ata(const char *device, ds_disk *disk, uint32_t timeout_ms)
{
    const struct ata_request attributes = { ATA_CMD_SMART, ATA_SMART_READ_DATA, 0, false };
    struct stat statbuf;
    uint8_t page[ATA_SECTOR_SIZE] = {0};
    uint64_t start = 0;
    int fd = -1;
    int error = ata_monotonic_ms(&start);

    disk->smart_health = DS_HEALTH_UNKNOWN;
    if (error == 0) {
        fd = open(device, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            error = errno;
        else if (fstat(fd, &statbuf) != 0)
            error = errno;
        else if (!S_ISBLK(statbuf.st_mode))
            error = ENOTBLK;
    }

    if (error == 0) {
        uint64_t deadline = start + timeout_ms;

        error = ata_execute(fd, &attributes, page, NULL, deadline);
        if (error == 0)
            ata_read_health(fd, disk, deadline);
        if (error == 0 || error == EOPNOTSUPP)
            ata_read_identify(fd, disk, deadline);
        if (error == 0) {
            error = ata_parse_attributes(page, disk);
            ata_read_smart_error_log(fd, disk, deadline);
            ata_read_phy_log(fd, disk, deadline);
        }
    }
    if (fd >= 0)
        close(fd);

    disk->smart_error = error;
    if (error == 0)
        disk->smart_state = DS_PROBE_OK;
    else if (error == EOPNOTSUPP || error == ENOTTY || error == EACCES || error == EPERM)
        disk->smart_state = DS_PROBE_UNAVAILABLE;
    else
        disk->smart_state = DS_PROBE_ERROR;
}
