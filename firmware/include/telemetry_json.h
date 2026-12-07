#pragma once

#include "telemetry_model.h"

namespace llm {

// Parses and validates a versioned lough.lab.telemetry.v1 JSON payload.
// Returns true if valid and populates `out`. On failure, `err_out` describes the cause.
bool parse_telemetry_json(
    const char* json_buf,
    size_t json_len,
    uint32_t now_ms,
    TelemetrySnapshot& out,
    char* err_out,
    size_t err_len);

}  // namespace llm
