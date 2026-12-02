/*
 * Linux NVMe SMART/Health Information Log reader.
 * 2026-12-02: add controller-wide, read-only health collection.
 */
#include "internal.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/nvme_ioctl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    NVME_ADMIN_GET_LOG_PAGE = 0x02,
    NVME_LOG_SMART_HEALTH = 0x02,
    /* Preserve pending asynchronous log-page events after reading their data. */
    NVME_LOG_RETAIN_ASYNC_EVENT = 1u << 15,
    NVME_STATUS_CODE_MASK = 0x7ff,
    NVME_STATUS_INVALID_OPCODE = 0x01,
    NVME_STATUS_INVALID_FIELD = 0x02
};

/* The NVMe log stores multibyte fields in little endian. */
struct nvme_health_log {
    uint8_t critical_warning;
    uint8_t temperature_kelvin[2];
    uint8_t available_spare;
    uint8_t available_spare_threshold;
    uint8_t percentage_used;
    uint8_t reserved_before_counters[122];
    uint8_t power_on_hours[16];
    uint8_t unsafe_shutdowns[16];
    uint8_t media_errors[16];
    uint8_t error_log_entries[16];
    uint8_t trailing_fields[320];
};

_Static_assert(sizeof(struct nvme_health_log) == 512, "NVMe health log is 512 bytes");
_Static_assert(offsetof(struct nvme_health_log, power_on_hours) == 128, "NVMe power-on hours offset");
_Static_assert(offsetof(struct nvme_health_log, media_errors) == 160, "NVMe media errors offset");
_Static_assert(offsetof(struct nvme_health_log, error_log_entries) == 176, "NVMe error log count offset");

/* Saturate the wire format's 128-bit counter into the public 64-bit field. */
static uint64_t read_counter(const uint8_t bytes[16])
{
    uint64_t value = 0;
    for (unsigned int index = 16; index > 0; --index) {
        if (value > UINT64_MAX >> 8) {
            value = UINT64_MAX;
            break;
        }
        value = (value << 8) | bytes[index - 1];
    }
    return value;
}

/* A connected controller or one of its block namespaces can issue this request. */
static int read_health_log(const char *device, struct nvme_health_log *log, uint32_t timeout_ms)
{
    int error = ETIMEDOUT;
    if (timeout_ms > 0) {
        int fd = open(device, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
        if (fd < 0) {
            error = errno;
        } else {
            struct stat node;
            if (fstat(fd, &node) < 0) {
                error = errno;
            } else if (!S_ISBLK(node.st_mode) && !S_ISCHR(node.st_mode)) {
                error = ENOTBLK;
            } else {
                struct nvme_admin_cmd command = {
                    .opcode = NVME_ADMIN_GET_LOG_PAGE,
                    .nsid = UINT32_MAX,
                    .addr = (uint64_t)(uintptr_t)log,
                    .data_len = (uint32_t)sizeof(*log),
                    .cdw10 = NVME_LOG_SMART_HEALTH | NVME_LOG_RETAIN_ASYNC_EVENT |
                             (((uint32_t)sizeof(*log) / 4u - 1u) << 16),
                    .timeout_ms = timeout_ms
                };
                int result = ioctl(fd, NVME_IOCTL_ADMIN_CMD, &command);
                if (result < 0) {
                    error = errno;
                } else if (result > 0) {
                    unsigned int status_code = (unsigned int)result & NVME_STATUS_CODE_MASK;
                    error = status_code == NVME_STATUS_INVALID_OPCODE ||
                            status_code == NVME_STATUS_INVALID_FIELD ? EOPNOTSUPP : EIO;
                } else {
                    error = 0;
                }
            }
            close(fd);
        }
    }
    return error;
}

/* Transfer fields only after the complete health log was obtained. */
static void record_health_log(const struct nvme_health_log *log, ds_disk *disk)
{
    disk->nvme_warning = log->critical_warning;
    disk->nvme_spare = log->available_spare;
    disk->nvme_spare_threshold = log->available_spare_threshold;
    disk->nvme_used = log->percentage_used;
    disk->nvme_media = read_counter(log->media_errors);
    disk->nvme_error_log = read_counter(log->error_log_entries);
    disk->power_hours = read_counter(log->power_on_hours);
    disk->smart_health = log->critical_warning == 0 ? DS_HEALTH_PASS : DS_HEALTH_FAIL;
    disk->available |= DS_DISK_NVME_WARNING | DS_DISK_NVME_SPARE | DS_DISK_NVME_SPARE_THRESHOLD |
                       DS_DISK_NVME_USED | DS_DISK_NVME_MEDIA | DS_DISK_NVME_ERROR_LOG |
                       DS_DISK_POWER_HOURS;

    uint32_t temperature = log->temperature_kelvin[0] | ((uint32_t)log->temperature_kelvin[1] << 8);
    if (temperature > 0 && temperature != UINT16_MAX) {
        disk->temperature_c = (int32_t)temperature - 273;
        disk->available |= DS_DISK_TEMPERATURE;
    }
}

/* A missing device, unsupported ioctl, or missing permission yields an unavailable probe. */
void ds_collect_nvme(const char *device, ds_disk *disk, uint32_t timeout_ms)
{
    _Alignas(uint64_t) struct nvme_health_log log = {0};
    int error = read_health_log(device, &log, timeout_ms);

    disk->smart_error = error;
    switch (error) {
    case 0:
        record_health_log(&log, disk);
        disk->smart_state = DS_PROBE_OK;
        break;
    case EACCES:
    case EPERM:
    case ENOENT:
    case ENODEV:
    case ENXIO:
    case ENOTBLK:
    case ENOTTY:
    case EOPNOTSUPP:
        disk->smart_state = DS_PROBE_UNAVAILABLE;
        break;
    default:
        disk->smart_state = DS_PROBE_ERROR;
        break;
    }
}
