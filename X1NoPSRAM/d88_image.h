#pragma once
#include <stdint.h>

struct D88Image {
  uint32_t ofs, size;
  char name[18];
};
