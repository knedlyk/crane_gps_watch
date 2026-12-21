#pragma once

#include <string>

// Explicitly separate from workout parsing and AGPS operations.
// No serial access if device is empty; no writes unless doWrite is true.
void runFirmwareUpload(const std::string& firmware, const std::string& device,
                       const std::string& backup, bool doWrite, bool allowCrossFlash);
