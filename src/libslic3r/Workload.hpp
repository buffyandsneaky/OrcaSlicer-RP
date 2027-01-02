#ifndef slic3r_Workload_hpp_
#define slic3r_Workload_hpp_

#include <algorithm>
#include <cstddef>

namespace Slic3r {

// Physical memory that is available now, 0 if unknown. It is a snapshot, not a reservation.
size_t available_work_memory();

// The number of workers for jobs which each need bytes_per_worker of scratch memory. All of them together stay below
// one eighth of the available memory, which leaves room for the input, the result and the rest of the application.
inline size_t scratch_workers(size_t cpus, size_t jobs, size_t bytes_per_worker, size_t available)
{
    const size_t by_memory = available / 8 / (std::max)(size_t(1), bytes_per_worker);
    return (std::max)(size_t(1), (std::min)({ cpus, jobs, by_memory }));
}

} // namespace Slic3r

#endif // slic3r_Workload_hpp_
