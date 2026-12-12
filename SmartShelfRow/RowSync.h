#pragma once

#include "RowPhoto.h"

bool startRowSync();
void offerSnapshot(const RowState &state);
uint32_t rowPhotoTime();
// Takes ownership of the JPEG, including when the event is dropped.
void offerRowPhoto(const RowPhoto &photo);
