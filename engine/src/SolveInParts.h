#pragma once

#include <array>
#include <cstddef>
#include <thread>

namespace dawg::wavetable
{

/**
    Works out a table's frames in four parts at once, one of them on the calling thread, and returns when all are done.

    @param count  How many frames.
    @param solve  Called as solve (first, last) for each part. A part mustn't depend on another, so the result is the same
                  however the threads run.
*/
template <typename Solve>
void solveInParts (size_t count, const Solve& solve)
{
    constexpr size_t parts = 4;
    std::array<std::jthread, parts - 1> others;

    for (size_t part = 0; part < others.size(); ++part)
        others[part] = std::jthread { solve, (part + 1) * count / parts, (part + 2) * count / parts };

    solve (0, count / parts);
}

} // namespace dawg::wavetable
