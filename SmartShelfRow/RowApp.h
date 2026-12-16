#pragma once

// The physical sketch checks DOUT after the 25th clock. A simulated scale
// can implement its own end-of-sample check.
bool scaleDataReleased();

// Return true if an extension handled the command.
using RowCommandHandler = bool (*)(const char *command);

void startRow(const char *startupMessage = "SmartShelf row starting");
void pollRow(RowCommandHandler handleExtraCommand = nullptr);
