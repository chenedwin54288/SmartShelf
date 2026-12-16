#pragma once

// The physical sketch checks DOUT after the 25th clock. A simulated scale
// can implement its own end-of-sample check.
bool scaleDataReleased();

// Return true if an extension handled the command.
using RowCommandHandler = bool (*)(const char *command);

// Check the saved policy before the cold-boot menu can start Wi-Fi.
bool savedRowOffline();
void startRow(const char *startupMessage = "SmartShelf row starting");
void pollRow(RowCommandHandler handleExtraCommand = nullptr);
