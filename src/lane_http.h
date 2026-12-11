#ifndef DISKSONDE_LANE_HTTP_H
#define DISKSONDE_LANE_HTTP_H

#include <stddef.h>

int ds_lane_duty_status(const char *input, size_t length);
int ds_lane_http(int argc, char *argv[]);

#endif
