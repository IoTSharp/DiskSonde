/* Built-in command-line and automation help. */
#ifndef DISKSONDE_HELP_H
#define DISKSONDE_HELP_H

#include <stdio.h>

int ds_help_locale_is_zh(void);
void ds_help_usage(FILE *out);
void ds_help_print(FILE *out, int zh, int ai_only);

#endif
