// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../../../Libraries/File/File.cpp"
#include "../../../Libraries/Threading/Atomic.cpp"
#include "../../../Libraries/Threading/ThreadPool.cpp"
#include "../../../Libraries/Threading/Threading.cpp"
#include "../../../Libraries/Time/Time.cpp"
#include "Protocol.h"
#include <math.h>

#include "Rule.h"
#include "SharedFrames.inl"

static WorkerState* state;
static Frame        benchmark;
static PackedFrame  pipeFrame;
static PackedFrame* display = &pipeFrame;

static float randomUnit()
{
    unsigned& seed = state->random;
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return float(seed >> 8) * (1.0f / 16777216.0f);
}

static Seed makeSeed(unsigned i)
{
    // Five winding filaments interleaved with a diffuse stellar disk.
    float u     = randomUnit();
    float r     = 0.035f + 0.96f * powf(u, 1.38f);
    float a     = randomUnit() * 6.2831853f;
    float noise = (randomUnit() + randomUnit() + randomUnit() - 1.5f);
    float s     = float(i % 5) * 1.256637f + 5.3f * logf(r + 0.21f) + noise * (0.16f + 0.4f * r);
    if (randomUnit() < 0.32f)
        s = a;
    return {r, a, s};
}

// Nearby vertices tend to hit the same screen tiles. Sort once, before a seed
// acquires simulation state. Fixed batches keep indices stable across worker swaps.
static unsigned prepareBatch(unsigned start)
{
    constexpr unsigned batch = 25000;
    static_assert(capacity % batch == 0);
    static Seed    scratch[batch];
    SC::Span<Seed> output(state->seeds + start, batch);

    // The first draws sample a prefix for the halo layers. Keep it representative.
    if (start == 0)
    {
        for (auto& item : output)
            item = makeSeed(start++);
        return start;
    }
    // a is in [0, 2*pi), r in [0, 1). Counting sort by angle and radius.
    auto     bucket            = [](const Seed& v) { return unsigned(v.a * 20.f) * 16 + unsigned(v.r * 16.f); };
    unsigned offsets[128 * 16] = {};
    for (auto& item : scratch)
    {
        item = makeSeed(start++);
        ++offsets[bucket(item)];
    }
    unsigned sum = 0;
    for (auto& offset : offsets)
    {
        const unsigned n = offset;
        offset           = sum;
        sum += n;
    }
    for (const auto& item : scratch)
        output[offsets[bucket(item)]++] = item;
    return start;
}

static Frame& target(Mode mode)
{
    return mode == Sample or mode == SamplePacked or mode == SampleSerial ? benchmark : state->simulation;
}

constexpr unsigned   lanes = 12;
static unsigned char histograms[lanes][gridSize];

// Independent histograms avoid atomic increments when many stars overlap.
// Saturating before addition gives the same R8 output as saturating the total.
static void mergeDensity(unsigned lane)
{
    auto* pixels = display->pixels;
    for (unsigned i = lane * gridSize / lanes; i < (lane + 1) * gridSize / lanes; ++i)
    {
        unsigned sum = 0;
        for (unsigned j = 0; j < lanes; ++j)
            sum += histograms[j][i];
        pixels[i] = sum > 255 ? 255 : static_cast<unsigned char>(sum);
    }
}
static void updateRange(const Command& cmd, Frame& frame, unsigned first, unsigned last, unsigned char* bins = nullptr)
{
    for (unsigned i = first; i < last; i++)
    {
        const Seed& seedData = state->seeds[i];
        Point       goal     = orbit(seedData.r, seedData.a, seedData.s, cmd.time);
        if (not isfinite(goal.x) or not isfinite(goal.y) or fabsf(goal.x) > 8 or fabsf(goal.y) > 8)
            goal = {0, 0};
        auto& p = frame.xy[i];
        if (cmd.blend == 1.f)
            p = goal;
        else if (cmd.blend != 0.f)
        {
            p.x += (goal.x - p.x) * cmd.blend;
            p.y += (goal.y - p.y) * cmd.blend;
        }
        if (bins)
        {
            int x = int((p.x + 2.f) * (gridSide / 4));
            int y = int((p.y + 2.f) * (gridSide / 4));
            if (p.x >= -2.f and p.y >= -2.f and unsigned(x) < gridSide and unsigned(y) < gridSide)
            {
                auto& cell = bins[y * gridSide + x];
                if (cell < 255)
                    ++cell;
            }
        }
        else if (isPacked(cmd.mode))
        {
            display->coordinates[2 * i]     = static_cast<short>(p.x * 4095.f);
            display->coordinates[2 * i + 1] = static_cast<short>(p.y * 4095.f);
        }
    }
}

int main(int argc, char** argv)
{
    SharedFrames shared;
    if (argc != 2)
        return 8;
    {
        SC::FileDescriptor file;
        SC::FileOpen       options(SC::FileOpen::ReadWrite);
        options.shareDelete = true;
        if (not file.open(SC::StringSpan::fromNullTerminated(argv[1], SC::StringEncoding::Utf8), options) or
            not shared.map(file))
            return 8;
    }
    SC::FileDescriptor input, output;
    if (not input.openStdInDuplicate() or not output.openStdOutDuplicate())
        return 1;
    state = &shared.state();
    Command              cmd;
    constexpr unsigned   taskCount = 32;
    SC::ThreadPool::Task tasks[taskCount];
    SC::ThreadPool       pool;
    if (not pool.create(12))
        return 5;
    for (unsigned k = 0; k < taskCount; ++k)
    {
        tasks[k].function = [&cmd, k]
        { updateRange(cmd, target(cmd.mode), k * cmd.count / taskCount, (k + 1) * cmd.count / taskCount); };
    }
    SC::ThreadPool::Task raster[lanes], merge[lanes];
    for (unsigned k = 0; k < lanes; ++k)
    {
        raster[k].function = [&cmd, k]
        {
            memset(histograms[k], 0, gridSize);
            updateRange(cmd, state->simulation, k * cmd.count / lanes, (k + 1) * cmd.count / lanes, histograms[k]);
        };
        merge[k].function = [k] { mergeDensity(k); };
    }
    if (not output.write(SC::Span<const char>("R", 1)))
        return 9;
    while (input.readExact(SC::Span<char>::reinterpret_object(cmd)))
    {
        if (cmd.count > capacity)
            return 2;
        if (cmd.mode == Restore)
        {
            SC::Span<const char> ack = pipeReply(state->simulation, cmd);
            if (state->simulation.header.count != cmd.count or not output.write(ack))
                return 3;
            continue;
        }
        display      = isShared(cmd.mode) ? &shared.slots()[secondSlot(cmd.mode)] : &pipeFrame;
        Frame& frame = target(cmd.mode);
        if (state->prepared == 0)
            state->random = 92463;
        while (state->prepared < cmd.count)
            state->prepared = prepareBatch(state->prepared);
        SC::Time::HighResolutionCounter begin;
        begin.snap();
        if (isDensity(cmd.mode))
        {
            for (unsigned k = 0; k < lanes; ++k)
                if (not pool.queueTask(raster[k]))
                    return 10;
            if (not pool.waitForAllTasks())
                return 11;
            for (unsigned k = 0; k < lanes; ++k)
                if (not pool.queueTask(merge[k]))
                    return 12;
            if (not pool.waitForAllTasks())
                return 13;
        }
        else if (cmd.mode == Serial or cmd.mode == SampleSerial or cmd.count < 32768)
        {
            updateRange(cmd, frame, 0, cmd.count);
        }
        else
        {
            for (unsigned k = 0; k < taskCount; ++k)
            {
                if (not pool.queueTask(tasks[k]))
                    return 6;
            }
            if (not pool.waitForAllTasks())
                return 7;
        }
        frame.header.ms =
            float(SC::Time::HighResolutionCounter().snap().subtractApproximate(begin).getSeconds() * 1000);
        frame.header.count = cmd.count;
        if (isPacked(cmd.mode))
            display->header = frame.header;
        SC::Span<const char> reply = isPacked(cmd.mode) and not isShared(cmd.mode)
                                         ? wireFrame(*display, cmd.count, cmd.mode)
                                         : pipeReply(frame, cmd);
        if (not output.write(reply))
            return 4;
    }
}
