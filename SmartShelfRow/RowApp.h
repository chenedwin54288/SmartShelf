#pragma once

// Return true when the command was handled and false to pass it to calibration.
using RowCommandHandler = bool (*)(const char *command);

void startRow(const char *startupMessage, bool lowPower = false);
void pollRow(RowCommandHandler handleExtraCommand = nullptr);
