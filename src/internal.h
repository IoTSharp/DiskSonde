/* Internal interfaces between the DiskSonde collector and static backends. */
#ifndef DISKSONDE_INTERNAL_H
#define DISKSONDE_INTERNAL_H

#include "disksonde.h"

void ds_collect_os(const ds_options *options, ds_report *report);
void ds_collect_ata(const char *device, ds_disk *disk, uint32_t timeout_ms);
void ds_collect_nvme(const char *device, ds_disk *disk, uint32_t timeout_ms);

#endif
