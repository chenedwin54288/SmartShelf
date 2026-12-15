#pragma once

// Return true when the command was handled and false to pass it to calibration.
using RowCommandHandler = bool (*)(const char *command);

void startRow(const char *startupMessage = "SmartShelf row starting");
void pollRow(RowCommandHandler handleExtraCommand = nullptr);
