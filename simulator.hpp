#ifndef SIMULATOR_HPP
#define SIMULATOR_HPP

#include "disk.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <random>
#include <string>

struct SimulationStats {
    uint64_t files_created = 0;
    uint64_t files_deleted = 0;
    uint64_t total_access_ops = 0;
    uint64_t total_disk_accesses = 0;
    uint64_t frag_samples = 0;
    double frag_percent_sum = 0.0;
    double max_frag_percent = 0.0;
    std::string termination_reason;
    double elapsed_seconds = 0.0;
};

class Simulator {
public:
    explicit Simulator(const DiskConfig& config,
                       int create_interval_sec = 2,
                       int phase2_delay_sec = 30,
                       int delete_interval_sec = 5,
                       int access_interval_sec = 5);

    void run();
    void request_stop(const std::string& reason);

private:
    Disk disk_;
    int create_interval_sec_;
    int phase2_delay_sec_;
    int delete_interval_sec_;
    int access_interval_sec_;

    std::mutex mtx_;
    std::condition_variable cv_;
    bool stop_requested_ = false;

    std::mt19937_64 rng_;
    std::chrono::steady_clock::time_point start_time_;
    SimulationStats stats_;

    void creator_loop();
    void deleter_loop();
    void accessor_loop();

    bool wait_interruptible(int seconds);
    double elapsed_seconds_locked() const;
    void record_fragmentation_locked();
    void print_final_statistics() const;
};

#endif
