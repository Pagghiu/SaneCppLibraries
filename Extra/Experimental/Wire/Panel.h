// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once

// Save this file to rebuild. Keep IDs stable. Try adding this member inside Control:
// [[wire::id(9), wire::range(0, 360)]] int rotation = 0;
struct [[wire::record]] Vec2
{
    [[wire::id(3), wire::range(60, 900)]] int  x = 120;
    [[wire::id(4), wire::range(135, 480)]] int y = 240;
};

struct [[wire::record]] Control
{
    [[wire::id(1)]] SC::String label;

    [[wire::id(2), wire::range(0, 4)]] int      kind  = 0;
    [[wire::id(8), wire::range(0, 24)]] int     ticks = 11;
    [[wire::id(6), wire::range(0, 100)]] int    value = 50;
    [[wire::id(10)]] Vec2                       position;
    [[wire::id(5), wire::range(65, 135)]] float scale = 100.0f;
    [[wire::id(7), wire::range(0, 4)]] int      color = 0;
};

struct [[wire::record]] Panel
{
    [[wire::id(1)]] SC::Vector<Control> controls;
};
