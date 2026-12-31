// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
constexpr unsigned capacity = 4000000;
enum Mode : unsigned
{
    Advance,
    Restore,
    Sample,
    SamplePacked,
    LivePacked,
    Serial,
    SampleSerial,
    SharedA,
    SharedB,
    DensityA,
    DensityB
};
struct Point
{
    float x, y;
};
struct Command
{
    unsigned count;
    Mode     mode;
    float    time, blend;
};
struct FrameHeader
{
    float    ms;
    unsigned count;
};
struct Frame
{
    FrameHeader header;
    Point       xy[capacity];

    SC::Span<char> positions(unsigned count)
    {
        SC::Span<Point> points;
        if (not SC::Span<Point>(xy).sliceStartLength(0, count, points))
            return {};
        return points.reinterpret_as_span_of<char>();
    }
};
constexpr unsigned gridSide = 1024;
constexpr unsigned gridSize = gridSide * gridSide;
struct PackedFrame
{
    FrameHeader header;
    union
    {
        short         coordinates[capacity * 2];
        unsigned char pixels[gridSize];
    };
};
static_assert(sizeof(short) == 2 and sizeof(Point) == 8 and sizeof(Frame) == 8 + capacity * 8 and
              sizeof(PackedFrame) == 8 + capacity * 4);
constexpr bool   isDensity(Mode mode) { return mode == DensityA or mode == DensityB; }
constexpr bool   secondSlot(Mode mode) { return mode == SharedB or mode == DensityB; }
constexpr bool   isShared(Mode mode) { return isDensity(mode) or mode == SharedA or mode == SharedB; }
constexpr bool   isPacked(Mode mode) { return isShared(mode) or mode == LivePacked or mode == SamplePacked; }
constexpr size_t frameSize(unsigned count, Mode mode = Advance)
{
    if (count > capacity)
        return 0;
    return sizeof(FrameHeader) +
           (isDensity(mode) ? gridSize : count * (isPacked(mode) ? 2 * sizeof(short) : sizeof(Point)));
}

// A pipe carries either a full wire frame or just the shared slot acknowledgement.
template <class Storage>
static SC::Span<char> wireFrame(Storage& storage, unsigned count, Mode mode = Advance)
{
    SC::Span<char> view;
    if (not SC::Span<char>::reinterpret_object(storage).sliceStartLength(0, frameSize(count, mode), view))
        return {};
    return view;
}
static SC::Span<char> pipeReply(Frame& frame, const Command& cmd)
{
    return (isShared(cmd.mode) or cmd.mode == Restore) ? SC::Span<char>::reinterpret_object(frame.header)
                                                       : wireFrame(frame, cmd.count, cmd.mode);
}
