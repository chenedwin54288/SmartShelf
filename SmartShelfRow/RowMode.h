#pragma once

enum class StartupMode { Running, Test };

StartupMode selectStartupMode(bool allowNetwork = true);
