// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

// HTTP and WebSocket carry the same count, time step and mode.
static bool frameRequest(SC::StringView params, unsigned& count, float& dt, int& mode)
{
    SC::StringView particles, rest, seconds, operation;
    int            amount;
    if (not params.splitOnce(",", particles, rest) or not rest.splitOnce(",", seconds, operation) or
        not particles.isIntegerNumber() or not particles.parseInt32(amount) or amount < 1024 or
        unsigned(amount) > capacity or not seconds.parseFloat(dt) or not isfinite(dt) or dt < 0 or dt > 0.15f or
        not operation.isIntegerNumber() or not operation.parseInt32(mode) or mode < 0 or mode > 8)
        return false;
    count = unsigned(amount);
    return true;
}

static bool livePort(unsigned& port)
{
    const char*    setting = getenv("SC_LIVE_PORT");
    SC::StringView text    = SC::StringView::fromNullTerminated(setting ? setting : "7843", SC::StringEncoding::Ascii);
    int            value;
    if (not text.isIntegerNumber() or not text.parseInt32(value) or value < 1024 or value > 65535)
        return false;
    port = unsigned(value);
    return true;
}
