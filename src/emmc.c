/*
 * Linux MMC 盘体身份、EXT_CSD 和运行证据的只读采集。
 * 2026-12-02 首次实现，依设备类型识别 eMMC，保留原始值及其采集来源。
 */
#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/magic.h>
#include <linux/major.h>
#include <sys/ioctl.h>
#include <linux/mmc/ioctl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>

enum {
    EXT_CSD_BYTES = 512,
    MMC_SEND_EXT_CSD = 8,
    MMC_RSP_PRESENT = 1u << 0,
    MMC_RSP_CRC = 1u << 2,
    MMC_RSP_OPCODE = 1u << 4,
    MMC_CMD_ADTC = 1u << 5,
    MMC_RSP_SPI_R1 = 1u << 7,
    MMC_REV_SEC_COUNT = 2,
    MMC_REV_HEALTH = 7
};

#define MMC_R1_ERROR_MASK UINT32_C(0xfff9a000)
#define DEBUGFS_ROOT "/sys/kernel/debug"

struct ext_csd_layout {
    uint8_t before_hs_timing[185];
    uint8_t hs_timing;
    uint8_t before_revision[6];
    uint8_t revision;
    uint8_t before_device_type[3];
    uint8_t device_type;
    uint8_t before_sec_count[15];
    uint8_t sec_count[4];
    uint8_t before_firmware[38];
    uint8_t firmware[8];
    uint8_t before_health[5];
    uint8_t pre_eol;
    uint8_t life_a;
    uint8_t life_b;
    uint8_t vendor_health[32];
    uint8_t after_health[210];
};

_Static_assert(sizeof(struct ext_csd_layout) == EXT_CSD_BYTES, "EXT_CSD transfer size");
_Static_assert(offsetof(struct ext_csd_layout, hs_timing) == 185, "HS_TIMING offset");
_Static_assert(offsetof(struct ext_csd_layout, device_type) == 196, "DEVICE_TYPE offset");
_Static_assert(offsetof(struct ext_csd_layout, sec_count) == 212, "SEC_COUNT offset");
_Static_assert(offsetof(struct ext_csd_layout, firmware) == 254, "FIRMWARE_VERSION offset");
_Static_assert(offsetof(struct ext_csd_layout, pre_eol) == 267, "PRE_EOL_INFO offset");
_Static_assert(offsetof(struct ext_csd_layout, vendor_health) == 270, "vendor health offset");
_Static_assert(sizeof(struct mmc_ioc_cmd) == 72, "MMC_IOC_CMD size");
_Static_assert(offsetof(struct mmc_ioc_cmd, data_ptr) == 64, "MMC_IOC_CMD pointer offset");

struct numeric_field {
    const char *name;
    uint32_t bit;
    uint64_t *value;
};

static int has_time(int64_t deadline)
{
    const int64_t now = ds_monotonic_ms();
    return now >= 0 && now < deadline;
}

static const char *last_component(const char *path)
{
    const char *separator = strrchr(path, '/');
    return separator == NULL ? path : separator + 1;
}

static int make_path(char path[PATH_MAX], const char *directory, const char *name)
{
    const int length = snprintf(path, PATH_MAX, "%s/%s", directory, name);
    return length >= 0 && length < PATH_MAX ? 0 : ENAMETOOLONG;
}

static int read_text(const char *directory, const char *name, char *text, size_t capacity)
{
    char path[PATH_MAX];
    int error = make_path(path, directory, name);
    text[0] = '\0';
    if (error == 0) {
        const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) {
            error = errno;
        } else {
            const ssize_t count = read(fd, text, capacity - 1);
            if (count < 0) {
                error = errno;
            } else if (count == 0) {
                error = ENODATA;
            } else if ((size_t)count == capacity - 1) {
                error = EOVERFLOW;
            } else if (memchr(text, '\0', (size_t)count) != NULL) {
                error = EINVAL;
            } else {
                size_t length = (size_t)count;
                for (; length > 0 && isspace((unsigned char)text[length - 1]); --length) {}
                text[length] = '\0';
            }
            (void)close(fd);
            if (error != 0) {
                text[0] = '\0';
            }
        }
    }
    return error;
}

static int next_number(const char **text, int base, uint64_t *value)
{
    const char *start = *text;
    for (; isspace((unsigned char)*start); ++start) {}
    if (!isdigit((unsigned char)*start) && !(base == 16 && isxdigit((unsigned char)*start))) {
        return EINVAL;
    }

    char *end = NULL;
    errno = 0;
    const unsigned long long parsed = strtoull(start, &end, base);
    if (errno == ERANGE || end == start || (*end != '\0' && !isspace((unsigned char)*end))) {
        return errno == ERANGE ? ERANGE : EINVAL;
    }

    *text = end;
    *value = (uint64_t)parsed;
    return 0;
}

static int read_number(const char *directory, const char *name, int base, uint64_t *value)
{
    char text[96];
    int error = read_text(directory, name, text, sizeof(text));
    if (error == 0) {
        const char *cursor = text;
        error = next_number(&cursor, base, value);
        if (error == 0 && *cursor != '\0') {
            error = EINVAL;
        }
    }
    return error;
}

static void collect_number(const char *directory, const char *name, int base,
                           uint32_t bit, uint32_t *value, ds_emmc *emmc)
{
    uint64_t number;
    if (read_number(directory, name, base, &number) == 0 && number <= UINT32_MAX) {
        *value = (uint32_t)number;
        emmc->available |= bit;
    }
}

static int member_name(const char *name, const char *prefix)
{
    const size_t length = strlen(prefix);
    if (strncmp(name, prefix, length) != 0 || !isdigit((unsigned char)name[length])) {
        return 0;
    }
    const char *index = name + length;
    for (; isdigit((unsigned char)*index); ++index) {}
    return *index == '\0';
}

static int resolve_block(dev_t device_number, char block[PATH_MAX])
{
    char path[96];
    (void)snprintf(path, sizeof(path), "/sys/dev/block/%u:%u",
                   major(device_number), minor(device_number));
    return realpath(path, block) != NULL ? 0 : errno;
}

static void read_link_name(const char *directory, const char *name, char *output, size_t size)
{
    char path[PATH_MAX], resolved[PATH_MAX];
    if (make_path(path, directory, name) == 0 && realpath(path, resolved) != NULL) {
        const char *component = last_component(resolved);
        if (strlen(component) < size) {
            (void)snprintf(output, size, "%s", component);
        }
    }
}

static void collect_card_ids(const char *card, ds_emmc *emmc)
{
    (void)read_text(card, "name", emmc->product, sizeof(emmc->product));
    (void)read_text(card, "date", emmc->date, sizeof(emmc->date));
    (void)read_text(card, "hwrev", emmc->cid_hwrev, sizeof(emmc->cid_hwrev));
    (void)read_text(card, "fwrev", emmc->sysfs_fwrev, sizeof(emmc->sysfs_fwrev));
    (void)read_text(card, "prv", emmc->cid_prv, sizeof(emmc->cid_prv));
    collect_number(card, "manfid", 16, DS_EMMC_MANFID, &emmc->manfid, emmc);
    collect_number(card, "oemid", 16, DS_EMMC_OEMID, &emmc->oemid, emmc);

    if ((emmc->available & DS_EMMC_MANFID) != 0) {
        const char *manufacturer = NULL;
        switch (emmc->manfid) {
        case 0x02: manufacturer = "SanDisk"; break;
        case 0x11: manufacturer = "Toshiba/Kioxia"; break;
        case 0x13: manufacturer = "Micron"; break;
        case 0x15: manufacturer = "Samsung"; break;
        case 0x90: manufacturer = "SK hynix"; break;
        }
        if (manufacturer != NULL) {
            (void)snprintf(emmc->manufacturer, sizeof(emmc->manufacturer), "%s", manufacturer);
        }
    }
}

static void collect_host(const char *card, ds_emmc *emmc)
{
    char host_path[PATH_MAX];
    (void)snprintf(host_path, sizeof(host_path), "%s", card);
    char *separator = strrchr(host_path, '/');
    if (separator != NULL) {
        *separator = '\0';
        const char *host = last_component(host_path);
        if (member_name(host, "mmc") && strlen(host) < sizeof(emmc->mmc_host)) {
            (void)snprintf(emmc->mmc_host, sizeof(emmc->mmc_host), "%s", host);
            read_link_name(host_path, "device", emmc->controller, sizeof(emmc->controller));
            read_link_name(host_path, "device/driver", emmc->controller_driver,
                           sizeof(emmc->controller_driver));
        }
    }
    read_link_name(card, "driver", emmc->block_driver, sizeof(emmc->block_driver));
}

static void collect_block_stats(const char *block, ds_emmc *emmc)
{
    char text[512];
    if (read_text(block, "stat", text, sizeof(text)) == 0) {
        const char *cursor = text;
        uint64_t values[7] = {0};
        size_t count = 0;
        for (; count < sizeof(values) / sizeof(values[0]); ++count) {
            if (next_number(&cursor, 10, &values[count]) != 0) {
                break;
            }
        }
        if (count == sizeof(values) / sizeof(values[0])) {
            emmc->read_ios = values[0];
            emmc->read_sectors = values[2];
            emmc->write_ios = values[4];
            emmc->write_sectors = values[6];
            emmc->available |= DS_EMMC_BLOCK_STATS;
        }
    }
}

static void collect_block(const char *block, const char *card, ds_emmc *emmc)
{
    uint64_t sectors;
    if (read_number(block, "size", 10, &sectors) == 0 && sectors <= UINT64_MAX / 512) {
        emmc->capacity_bytes = sectors * 512;
        emmc->available |= DS_EMMC_CAPACITY;
    }
    collect_number(block, "ro", 10, DS_EMMC_READ_ONLY, &emmc->read_only, emmc);
    collect_number(block, "removable", 10, DS_EMMC_REMOVABLE, &emmc->removable, emmc);
    collect_number(block, "queue/logical_block_size", 10, DS_EMMC_LOGICAL_BLOCK,
                   &emmc->logical_block_bytes, emmc);
    collect_number(block, "queue/physical_block_size", 10, DS_EMMC_PHYSICAL_BLOCK,
                   &emmc->physical_block_bytes, emmc);
    collect_number(card, "erase_size", 10, DS_EMMC_ERASE_SIZE, &emmc->erase_bytes, emmc);
    collect_block_stats(block, emmc);
}

/* 仅采集同一父盘上直接承载目标文件系统的分区。 */
static void collect_ext4(const char *path, const char *block, ds_emmc *emmc)
{
    struct stat info;
    char source[PATH_MAX];
    if (stat(path, &info) != 0 || resolve_block(info.st_dev, source) != 0) {
        return;
    }

    const char *name = last_component(source);
    const size_t block_length = strlen(block);
    if (strcmp(source, block) != 0 &&
        (strncmp(source, block, block_length) != 0 || source[block_length] != '/' ||
         name != source + block_length + 1)) {
        return;
    }
    if (strlen(name) >= sizeof(emmc->partition)) {
        return;
    }
    (void)snprintf(emmc->partition, sizeof(emmc->partition), "%s", name);

    char ext4[PATH_MAX];
    if (make_path(ext4, "/sys/fs/ext4", name) == 0) {
        const struct numeric_field fields[] = {
            {"errors_count", DS_EMMC_EXT4_ERRORS, &emmc->ext4_errors},
            {"first_error_time", DS_EMMC_EXT4_FIRST_ERROR, &emmc->ext4_first_error_epoch},
            {"last_error_time", DS_EMMC_EXT4_LAST_ERROR, &emmc->ext4_last_error_epoch},
            {"lifetime_write_kbytes", DS_EMMC_EXT4_LIFETIME_WRITE, &emmc->ext4_lifetime_write_kib},
            {"session_write_kbytes", DS_EMMC_EXT4_SESSION_WRITE, &emmc->ext4_session_write_kib}
        };
        for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            if (read_number(ext4, fields[i].name, 10, fields[i].value) == 0) {
                emmc->available |= fields[i].bit;
            }
        }
    }
}

static void encode_hex(char *output, const uint8_t *bytes, size_t count)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < count; ++i) {
        output[i * 2] = digits[bytes[i] >> 4];
        output[i * 2 + 1] = digits[bytes[i] & 15u];
    }
    output[count * 2] = '\0';
}

/* 按 EXT_CSD 修订号记录该版本定义的寄存器，保留厂商原始区。 */
void ds_emmc_decode_ext_csd(const uint8_t bytes[512], ds_emmc *emmc)
{
    struct ext_csd_layout ext;
    memcpy(&ext, bytes, sizeof(ext));
    emmc->ext_csd_rev = ext.revision;
    emmc->ext_csd_hs_timing = ext.hs_timing;
    emmc->ext_csd_device_type = ext.device_type;
    emmc->available |= DS_EMMC_EXT_CSD_REV | DS_EMMC_HS_TIMING | DS_EMMC_DEVICE_TYPE;

    if (ext.revision >= MMC_REV_SEC_COUNT) {
        emmc->ext_csd_sectors = (uint64_t)ext.sec_count[0] |
                               (uint64_t)ext.sec_count[1] << 8 |
                               (uint64_t)ext.sec_count[2] << 16 |
                               (uint64_t)ext.sec_count[3] << 24;
        emmc->available |= DS_EMMC_SEC_COUNT;
    }

    if (ext.revision >= MMC_REV_HEALTH) {
        emmc->pre_eol = ext.pre_eol;
        emmc->life_a = ext.life_a;
        emmc->life_b = ext.life_b;
        encode_hex(emmc->firmware_hex, ext.firmware, sizeof(ext.firmware));
        encode_hex(emmc->vendor_health_hex, ext.vendor_health, sizeof(ext.vendor_health));
        emmc->available |= DS_EMMC_PRE_EOL | DS_EMMC_LIFE_A | DS_EMMC_LIFE_B |
                           DS_EMMC_EXT_CSD_FIRMWARE | DS_EMMC_VENDOR_HEALTH;
    }
}

/* 以只读方式打开已验证的整盘，仅发送一次 eMMC CMD8 读传输。 */
static int read_live_ext_csd(const char *device, dev_t expected, int64_t deadline,
                             uint8_t bytes[EXT_CSD_BYTES])
{
    if (!has_time(deadline)) {
        return ETIMEDOUT;
    }
    const int fd = open(device, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) {
        return errno;
    }

    int error = 0;
    struct stat opened;
    if (fstat(fd, &opened) != 0) {
        error = errno;
    } else if (!S_ISBLK(opened.st_mode) || opened.st_rdev != expected) {
        error = ENODEV;
    } else if (!has_time(deadline)) {
        error = ETIMEDOUT;
    } else {
        struct mmc_ioc_cmd command = {
            .write_flag = 0,
            .opcode = MMC_SEND_EXT_CSD,
            .flags = MMC_RSP_SPI_R1 | MMC_RSP_PRESENT | MMC_RSP_CRC | MMC_RSP_OPCODE | MMC_CMD_ADTC,
            .blksz = EXT_CSD_BYTES,
            .blocks = 1
        };
        mmc_ioc_cmd_set_data(command, bytes);
        const int ioctl_result = ioctl(fd, MMC_IOC_CMD, &command);
        if (ioctl_result < 0) {
            error = errno;
        } else if (ioctl_result > 0 || (command.response[0] & MMC_R1_ERROR_MASK) != 0) {
            error = EIO;
        }
    }
    (void)close(fd);
    return error;
}

/* sysfs 提供驱动缓存的寿命字段，读取值必须属于同一来源。 */
static int read_cached_health(const char *card, ds_emmc *emmc)
{
    uint64_t revision;
    const int revision_error = read_number(card, "rev", 16, &revision);
    if (revision_error == 0 && revision < MMC_REV_HEALTH) {
        return ENOTSUP;
    }

    uint64_t pre_eol = 0, life_a = 0, life_b = 0;
    int pre_eol_error = read_number(card, "pre_eol_info", 16, &pre_eol);
    if (pre_eol_error == 0 && pre_eol > UINT8_MAX) {
        pre_eol_error = EINVAL;
    }

    char life_time[40];
    int life_error = read_text(card, "life_time", life_time, sizeof(life_time));
    if (life_error == 0) {
        const char *cursor = life_time;
        if (next_number(&cursor, 16, &life_a) != 0 || next_number(&cursor, 16, &life_b) != 0 ||
            *cursor != '\0' || life_a > UINT8_MAX || life_b > UINT8_MAX) {
            life_error = EINVAL;
        }
    }

    if (pre_eol_error == 0) {
        emmc->pre_eol = (uint32_t)pre_eol;
        emmc->available |= DS_EMMC_PRE_EOL;
    }
    if (life_error == 0) {
        emmc->life_a = (uint32_t)life_a;
        emmc->life_b = (uint32_t)life_b;
        emmc->available |= DS_EMMC_LIFE_A | DS_EMMC_LIFE_B;
    }
    if (pre_eol_error == 0 || life_error == 0) {
        if (revision_error == 0 && revision <= UINT8_MAX) {
            emmc->ext_csd_rev = (uint32_t)revision;
            emmc->available |= DS_EMMC_EXT_CSD_REV;
        }
        return 0;
    }
    return life_error != ENOENT ? life_error : pre_eol_error;
}

/* 仅使用已经挂载的 debugfs，旧内核按 0..511 的顺序打印寄存器。 */
static int read_debug_ext_csd(const char *host_debug, const char *card,
                              uint8_t bytes[EXT_CSD_BYTES])
{
    char directory[PATH_MAX];
    int error = make_path(directory, host_debug, last_component(card));
    if (error == 0) {
        char text[EXT_CSD_BYTES * 2 + 3];
        error = read_text(directory, "ext_csd", text, sizeof(text));
        if (error == 0 && strlen(text) != EXT_CSD_BYTES * 2) {
            error = EINVAL;
        }
        for (size_t i = 0; error == 0 && i < EXT_CSD_BYTES; ++i) {
            const char pair[] = { text[i * 2], text[i * 2 + 1], '\0' };
            const char *cursor = pair;
            uint64_t value;
            if (!isxdigit((unsigned char)pair[0]) || !isxdigit((unsigned char)pair[1]) ||
                next_number(&cursor, 16, &value) != 0 || *cursor != '\0') {
                error = EINVAL;
            } else {
                bytes[i] = (uint8_t)value;
            }
        }
    }
    return error;
}

static void collect_health(const char *device, dev_t device_number, const char *card,
                           const char *host_debug, int64_t deadline, ds_emmc *emmc)
{
    uint8_t bytes[EXT_CSD_BYTES] = {0};
    emmc->ioctl_error = read_live_ext_csd(device, device_number, deadline, bytes);

    int error = emmc->ioctl_error;
    if (error == 0) {
        ds_emmc_decode_ext_csd(bytes, emmc);
        emmc->health_source = DS_EMMC_SOURCE_IOCTL;
    } else if (has_time(deadline)) {
        const int cached_error = read_cached_health(card, emmc);
        if (cached_error == 0) {
            emmc->health_source = DS_EMMC_SOURCE_SYSFS;
            error = 0;
        } else {
            /* 已失败的盘体命令不重试。仅当 ioctl 接口不可用时，用旧内核的读取入口。 */
            const int ioctl_unavailable = error == EACCES || error == EPERM || error == ENOTTY ||
                                          error == ENOSYS || error == ENOTSUP;
            if (ioctl_unavailable && cached_error != ENOTSUP && host_debug[0] != '\0' &&
                has_time(deadline)) {
                const int debug_error = read_debug_ext_csd(host_debug, card, bytes);
                if (debug_error == 0) {
                    ds_emmc_decode_ext_csd(bytes, emmc);
                    emmc->health_source = DS_EMMC_SOURCE_DEBUGFS;
                    error = 0;
                } else if (debug_error != ENOENT && debug_error != EACCES && debug_error != EPERM) {
                    error = debug_error;
                }
            }
        }
    }

    if (error == 0 && (emmc->available & (DS_EMMC_PRE_EOL | DS_EMMC_LIFE_A | DS_EMMC_LIFE_B)) == 0) {
        error = ENOTSUP;
    }
    emmc->health_error = error;
    switch (error) {
    case 0:
        emmc->health_state = DS_PROBE_OK;
        break;
    case ENOENT:
    case EPERM:
    case EACCES:
    case ENOTTY:
    case ENOSYS:
    case ENOTSUP:
        emmc->health_state = DS_PROBE_UNAVAILABLE;
        break;
    default:
        emmc->health_state = DS_PROBE_ERROR;
        break;
    }
}

/* debugfs 的主控统计与时序依内核和驱动而异，只接受识别出的字段。 */
static void collect_host_debug(const char *host_debug, ds_emmc *emmc)
{
    char text[2048];
    if (read_text(host_debug, "ios", text, sizeof(text)) == 0) {
        char *resume = NULL;
        char *line = strtok_r(text, "\n", &resume);
        for (size_t i = 0; i < 32 && line != NULL; ++i, line = strtok_r(NULL, "\n", &resume)) {
            const char *value = strchr(line, ':');
            if (value == NULL) {
                continue;
            }
            ++value;
            if ((strncmp(line, "clock:", 6) == 0 || strncmp(line, "actual clock:", 13) == 0) &&
                next_number(&value, 10, &emmc->bus_clock_hz) == 0) {
                emmc->available |= DS_EMMC_BUS_CLOCK;
            } else if (strncmp(line, "bus width:", 10) == 0) {
                /* Linux 先打印枚举，括号内才是线数。 */
                const char *width = strchr(value, '(');
                uint64_t parsed;
                if (width != NULL) {
                    ++width;
                    if (next_number(&width, 10, &parsed) == 0 && parsed <= UINT32_MAX) {
                        emmc->bus_width = (uint32_t)parsed;
                        emmc->available |= DS_EMMC_BUS_WIDTH;
                    }
                }
            } else if (strncmp(line, "timing spec:", 12) == 0) {
                const char *timing = strchr(value, '(');
                const char *end = timing == NULL ? NULL : strchr(timing, ')');
                if (end != NULL && (size_t)(end - timing) <= sizeof(emmc->timing)) {
                    (void)snprintf(emmc->timing, sizeof(emmc->timing), "%.*s",
                                   (int)(end - timing - 1), timing + 1);
                }
            }
        }
    }

    if (read_text(host_debug, "err_stats", text, sizeof(text)) == 0) {
        const struct numeric_field fields[] = {
            {"# Command CRC Errors Occurred", DS_EMMC_HOST_CMD_CRC, &emmc->host_cmd_crc},
            {"# Data CRC Errors Occurred", DS_EMMC_HOST_DATA_CRC, &emmc->host_data_crc},
            {"# Command Timeout Occurred", DS_EMMC_HOST_CMD_TIMEOUT, &emmc->host_cmd_timeout},
            {"# Data Timeout Occurred", DS_EMMC_HOST_DATA_TIMEOUT, &emmc->host_data_timeout},
            {"# ADMA Error Occurred", DS_EMMC_HOST_ADMA, &emmc->host_adma}
        };
        char *resume = NULL;
        char *line = strtok_r(text, "\n", &resume);
        for (size_t i = 0; i < 32 && line != NULL; ++i, line = strtok_r(NULL, "\n", &resume)) {
            char *separator = strchr(line, ':');
            if (separator == NULL) {
                continue;
            }
            *separator = '\0';
            const char *value = separator + 1;
            for (size_t j = 0; j < sizeof(fields) / sizeof(fields[0]); ++j) {
                if (strcmp(line, fields[j].name) == 0 &&
                    next_number(&value, 10, fields[j].value) == 0 && *value == '\0') {
                    emmc->available |= fields[j].bit;
                    break;
                }
            }
        }
    }
}

static int identify_emmc(const char *device, char block[PATH_MAX], char card[PATH_MAX],
                         dev_t *number, ds_emmc *emmc)
{
    struct stat device_node;
    char card_link[PATH_MAX];
    int error;
    if (stat(device, &device_node) != 0) {
        error = errno;
    } else if (!S_ISBLK(device_node.st_mode)) {
        error = ENOTBLK;
    } else if ((error = resolve_block(device_node.st_rdev, block)) == 0) {
        if (!member_name(last_component(block), "mmcblk")) {
            error = ENOTSUP;
        } else if ((error = make_path(card_link, block, "device")) == 0) {
            if (realpath(card_link, card) == NULL) {
                error = errno;
            } else {
                error = read_text(card, "type", emmc->card_type, sizeof(emmc->card_type));
                if (error == 0 && strcmp(emmc->card_type, "MMC") != 0) {
                    error = ENOTSUP;
                }
            }
        }
    }

    if (error == 0) {
        *number = device_node.st_rdev;
    }
    return error;
}

/* 身份可确认时，运行证据和寿命接口各自按可用性返回。 */
int ds_collect_emmc(const char *device, const char *path, int64_t deadline, ds_emmc *emmc)
{
    char block[PATH_MAX], card[PATH_MAX];
    dev_t number = 0;
    const int error = identify_emmc(device, block, card, &number, emmc);
    emmc->identity_error = error;
    emmc->identity_state = error == 0 ? DS_PROBE_OK :
        error == ENOTSUP || error == ENOENT || error == ENODEV ||
        error == EACCES || error == EPERM ? DS_PROBE_UNAVAILABLE : DS_PROBE_ERROR;

    if (error == 0) {
        collect_card_ids(card, emmc);
        collect_host(card, emmc);
        char host_debug[PATH_MAX] = {0};
        struct statfs debugfs;
        if (emmc->mmc_host[0] != '\0' && statfs(DEBUGFS_ROOT, &debugfs) == 0 &&
            (unsigned long)debugfs.f_type == DEBUGFS_MAGIC &&
            make_path(host_debug, DEBUGFS_ROOT, emmc->mmc_host) != 0) {
            host_debug[0] = '\0';
        }

        if (has_time(deadline)) {
            collect_block(block, card, emmc);
            collect_ext4(path, block, emmc);
        }
        collect_health(device, number, card, host_debug, deadline, emmc);
        if (has_time(deadline) && host_debug[0] != '\0') {
            collect_host_debug(host_debug, emmc);
        }
    }
    return error;
}
