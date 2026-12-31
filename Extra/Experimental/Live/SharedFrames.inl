// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

struct Seed
{
    float r, a, s;
};

struct WorkerState
{
    Frame    simulation;
    Seed     seeds[capacity];
    unsigned prepared;
    unsigned random;

    bool copySeeds(const WorkerState& previous, unsigned limit)
    {
        if (limit < prepared or limit > capacity)
            return false;
        if (limit > prepared)
            memcpy(seeds + prepared, previous.seeds + prepared, (limit - prepared) * sizeof(Seed));
        prepared = limit;
        return true;
    }

    // Only the final handoff reads mutable positions and the generator cursor.
    bool restore(const WorkerState& previous)
    {
        const unsigned count = previous.simulation.header.count;
        if (count > previous.prepared or not copySeeds(previous, previous.prepared))
            return false;
        simulation.header = previous.simulation.header;
        random            = previous.random;
        memcpy(simulation.xy, previous.simulation.xy, count * sizeof(Point));
        return true;
    }
};

// The command pipe grants the worker a free slot. The reply returns it after the pool joins.
struct SharedFrames
{
    struct Storage
    {
        WorkerState state;
        PackedFrame slots[2];
    };
    static constexpr size_t length = sizeof(Storage);

    bool map(const SC::FileDescriptor& file)
    {
        if (not mapping.map(file))
            return false;
        if (mapping.bytes().sizeInBytes() == length)
            return true;
        reset();
        return false;
    }

    Storage&              storage() { return mapping.bytes().reinterpret_as_span_of<Storage>()[0]; }
    WorkerState&          state() { return storage().state; }
    SC::Span<PackedFrame> slots() { return storage().slots; }
    void                  reset() { (void)mapping.unmap(); }

  private:
    SC::FileMapping mapping;
};
