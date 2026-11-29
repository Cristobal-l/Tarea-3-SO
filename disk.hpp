#ifndef DISK_HPP
#define DISK_HPP

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

enum class AllocationMethod {
    CONTIGUOUS = 1,
    LINKED = 2,
    INDEXED = 3
};

enum class BlockType {
    FREE = 0,
    DATA = 1,
    INDEX = 2
};

struct FileEntry {
    int id = 0;
    std::string name;
    uint64_t size_bytes = 0;        // tamaño en bytes
    uint64_t data_blocks = 0;       // bloques de datos
    uint64_t index_blocks = 0;      // bloques índice
    uint64_t total_blocks = 0;      // data_blocks + index_blocks
    int start_block = -1;
    int end_block = -1;             // enlazada: último bloque
    uint64_t internal_frag_bytes = 0; // desperdicio en el último bloque de datos
};

struct AllocationResult {
    bool success = false;
    bool external_fragmentation_failure = false;
    FileEntry file;
    uint64_t blocks_needed = 0;
    uint64_t free_blocks_available = 0;
    uint64_t largest_contiguous_hole = 0;
    std::string message;
};

struct AccessResult {
    bool success = false;
    int file_id = 0;
    std::string file_name;
    uint64_t file_size_bytes = 0;
    uint64_t logical_byte_offset = 0;
    uint64_t logical_block_index = 0;
    uint64_t offset_in_block = 0;
    int physical_block = -1;
    int index_block_used = -1;      // para asignación indexada
    uint64_t accesses_required = 0;
};

struct FragmentationMetrics {
    uint64_t free_blocks = 0;
    uint64_t largest_free_segment = 0;
    uint64_t free_segments_count = 0;
    double external_frag_percent = 0.0;
    uint64_t internal_frag_bytes = 0;
};

struct DiskConfig {
    uint64_t disk_size_mb = 0;
    uint64_t block_size_kb = 0;
    AllocationMethod method = AllocationMethod::CONTIGUOUS;
    uint64_t min_file_kb = 0;
    uint64_t max_file_kb = 0;
};

class Disk {
public:
    static constexpr uint64_t POINTER_SIZE_BYTES = 4; // puntero 4 bytes

    explicit Disk(const DiskConfig& config);

    AllocationResult create_file(uint64_t size_kb);
    bool delete_random_file(uint64_t random_index, FileEntry& deleted_out);
    AccessResult access_random_position(uint64_t random_file_index, uint64_t random_byte_seed);

    FragmentationMetrics compute_fragmentation() const;

    uint64_t total_blocks() const { return total_blocks_; }
    uint64_t used_blocks() const { return used_blocks_; }
    uint64_t used_data_blocks() const { return used_data_blocks_; }
    uint64_t used_index_blocks() const { return used_index_blocks_; }
    uint64_t free_blocks() const { return total_blocks_ - used_blocks_; }
    uint64_t block_size_bytes() const { return block_size_bytes_; }
    uint64_t active_file_count() const { return active_file_ids_.size(); }
    AllocationMethod method() const { return config_.method; }
    const DiskConfig& config() const { return config_; }

    static std::string method_to_string(AllocationMethod m);

private:
    DiskConfig config_;
    uint64_t block_size_bytes_;
    uint64_t total_blocks_;
    uint64_t used_blocks_ = 0;
    uint64_t used_data_blocks_ = 0;
    uint64_t used_index_blocks_ = 0;
    int next_file_id_ = 1;

    // representacion del disco bloque a bloque
    std::vector<BlockType> block_types_;
    std::vector<int> block_owners_;     // -1 si está libre si no ID del archivo
    std::vector<int> next_block_;       // para asignación enlazada y encadenamiento de bloques índice

    // contenido de los bloques índice
    std::unordered_map<int, std::vector<int>> index_block_entries_;

    // tabla de archivos activos
    std::unordered_map<int, FileEntry> files_;
    std::vector<int> active_file_ids_;

    AllocationResult allocate_contiguous(uint64_t size_bytes);
    AllocationResult allocate_linked(uint64_t size_bytes);
    AllocationResult allocate_indexed(uint64_t size_bytes);

    void free_file_blocks(const FileEntry& entry);
    uint64_t find_largest_contiguous_free(int& best_start_out) const;
    int find_first_contiguous_fit(uint64_t needed) const;
    std::vector<int> collect_free_blocks(uint64_t count) const;
};

#endif
