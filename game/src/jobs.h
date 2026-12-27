#pragma once

#include <functional>

// Work for the player's other processor cores. In a browser that does not let pages use
// them, the work is done bit by bit between frames instead.
namespace jobs {

void start();
void add(std::function<void()> work);
void run_for(double milliseconds);  // does nothing if there are threads
int threads();

}  // namespace jobs
