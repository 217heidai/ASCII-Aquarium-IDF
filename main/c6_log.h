// [C6] serial log prefix, kept so the new firmware's debug output can be
// compared line-by-line with the Arduino build's output.
#pragma once

#include <stdio.h>

#define C6_LOG(fmt, ...) printf("[C6] " fmt "\n", ##__VA_ARGS__)
