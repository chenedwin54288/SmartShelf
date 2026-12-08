#pragma once

#ifndef SMARTSHELF_BENCH
#define SMARTSHELF_BENCH 0
#endif

#if !SMARTSHELF_BENCH
#include "RowController.h"

void startRowVision();
void pollRowVision(RowController &row, uint32_t now);
#endif
