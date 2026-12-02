/* Internal interfaces between the DiskSonde collector and static backends. */
#ifndef DISKSONDE_INTERNAL_H
#define DISKSONDE_INTERNAL_H

#include "disksonde.h"

void ds_collect_os(const ds_options *options, ds_report *report);
void ds_collect_os_v2(const ds_options *options, ds_report *report, ds_emmc *emmc);
void ds_collect_ata(const char *device, ds_disk *disk, uint32_t timeout_ms);
void ds_collect_nvme(const char *device, ds_disk *disk, uint32_t timeout_ms);
int64_t ds_monotonic_ms(void);
int ds_collect_emmc(const char *device, const char *path, int64_t deadline, ds_emmc *emmc);
void ds_emmc_decode_ext_csd(const uint8_t bytes[512], ds_emmc *emmc);

#endif
