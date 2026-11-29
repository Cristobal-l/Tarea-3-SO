#include "disk.hpp"

#include <algorithm>
#include <sstream>

Disk::Disk(const DiskConfig& config)
    : config_(config),
      block_size_bytes_(config.block_size_kb * 1024ULL),
      total_blocks_((config.disk_size_mb * 1024ULL) / config.block_size_kb),
      block_types_(total_blocks_, BlockType::FREE),
      block_owners_(total_blocks_, -1),
      next_block_(total_blocks_, -1) {}

std::string Disk::method_to_string(AllocationMethod m) {
    switch (m) {
        case AllocationMethod::CONTIGUOUS:
            return "Contigua";
        case AllocationMethod::LINKED:
            return "Enlazada";
        case AllocationMethod::INDEXED:
            return "Indexada";
    }
    return "Desconocido";
}

uint64_t Disk::find_largest_contiguous_free(int& best_start_out) const {
    uint64_t max_run = 0;
    uint64_t current_run = 0;
    int current_start = -1;
    best_start_out = -1;

    for (uint64_t i = 0; i < total_blocks_; ++i) {
        if (block_types_[i] == BlockType::FREE) {
            if (current_run == 0) {
                current_start = static_cast<int>(i);
            }
            ++current_run;
            if (current_run > max_run) {
                max_run = current_run;
                best_start_out = current_start;
            }
        } else {
            current_run = 0;
        }
    }
    return max_run;
}

int Disk::find_first_contiguous_fit(uint64_t needed) const {
    uint64_t current_run = 0;
    int current_start = -1;

    for (uint64_t i = 0; i < total_blocks_; ++i) {
        if (block_types_[i] == BlockType::FREE) {
            if (current_run == 0) {
                current_start = static_cast<int>(i);
            }
            ++current_run;
            if (current_run == needed) {
                return current_start;
            }
        } else {
            current_run = 0;
        }
    }
    return -1;
}

std::vector<int> Disk::collect_free_blocks(uint64_t count) const {
    std::vector<int> selected;
    selected.reserve(count);
    for (uint64_t i = 0; i < total_blocks_ && selected.size() < count; ++i) {
        if (block_types_[i] == BlockType::FREE) {
            selected.push_back(static_cast<int>(i));
        }
    }
    return selected;
}

AllocationResult Disk::create_file(uint64_t size_kb) {
    uint64_t size_bytes = size_kb * 1024ULL;
    switch (config_.method) {
        case AllocationMethod::CONTIGUOUS:
            return allocate_contiguous(size_bytes);
        case AllocationMethod::LINKED:
            return allocate_linked(size_bytes);
        case AllocationMethod::INDEXED:
            return allocate_indexed(size_bytes);
    }
    AllocationResult err;
    err.message = "Mecanismo de asignacion invalido";
    return err;
}

AllocationResult Disk::allocate_contiguous(uint64_t size_bytes) {
    AllocationResult res;
    uint64_t needed = (size_bytes + block_size_bytes_ - 1) / block_size_bytes_;
    res.blocks_needed = needed;
    res.free_blocks_available = free_blocks();

    int largest_start = -1;
    res.largest_contiguous_hole = find_largest_contiguous_free(largest_start);

    if (res.free_blocks_available < needed) {
        res.success = false;
        res.external_fragmentation_failure = false;
        std::ostringstream oss;
        oss << "Espacio insuficiente en disco (requeridos: " << needed
            << " bloques, libres totales: " << res.free_blocks_available << " bloques).";
        res.message = oss.str();
        return res;
    }

    int start = find_first_contiguous_fit(needed);
    if (start == -1) {
        res.success = false;
        res.external_fragmentation_failure = true;
        std::ostringstream oss;
        oss << "Fragmentacion externa impide asignacion contigua (requeridos: " << needed
            << " bloques contiguos, libres totales: " << res.free_blocks_available
            << ", mayor hueco contiguo: " << res.largest_contiguous_hole << ").";
        res.message = oss.str();
        return res;
    }

    FileEntry entry;
    entry.id = next_file_id_++;
    entry.name = "archivo_" + std::to_string(entry.id);
    entry.size_bytes = size_bytes;
    entry.data_blocks = needed;
    entry.index_blocks = 0;
    entry.total_blocks = needed;
    entry.start_block = start;
    entry.end_block = start + static_cast<int>(needed) - 1;
    entry.internal_frag_bytes = (needed * block_size_bytes_) - size_bytes;

    for (uint64_t i = 0; i < needed; ++i) {
        uint64_t idx = static_cast<uint64_t>(start) + i;
        block_types_[idx] = BlockType::DATA;
        block_owners_[idx] = entry.id;
        next_block_[idx] = -1;
    }

    used_blocks_ += needed;
    used_data_blocks_ += needed;
    files_[entry.id] = entry;
    active_file_ids_.push_back(entry.id);

    res.success = true;
    res.file = entry;
    return res;
}

AllocationResult Disk::allocate_linked(uint64_t size_bytes) {
    AllocationResult res;
    uint64_t usable_per_block = block_size_bytes_ - POINTER_SIZE_BYTES;
    uint64_t needed = (size_bytes + usable_per_block - 1) / usable_per_block;

    res.blocks_needed = needed;
    res.free_blocks_available = free_blocks();

    if (res.free_blocks_available < needed) {
        res.success = false;
        res.external_fragmentation_failure = false;
        std::ostringstream oss;
        oss << "Espacio insuficiente en disco para asignacion enlazada (requeridos: " << needed
            << " bloques incluyendo punteros de " << POINTER_SIZE_BYTES
            << " B/bloque, libres: " << res.free_blocks_available << ").";
        res.message = oss.str();
        return res;
    }

    std::vector<int> blocks = collect_free_blocks(needed);

    FileEntry entry;
    entry.id = next_file_id_++;
    entry.name = "archivo_" + std::to_string(entry.id);
    entry.size_bytes = size_bytes;
    entry.data_blocks = needed;
    entry.index_blocks = 0;
    entry.total_blocks = needed;
    entry.start_block = blocks.front();
    entry.end_block = blocks.back();
    entry.internal_frag_bytes = (needed * usable_per_block) - size_bytes;

    for (uint64_t i = 0; i < needed; ++i) {
        int b = blocks[i];
        block_types_[b] = BlockType::DATA;
        block_owners_[b] = entry.id;
        next_block_[b] = (i + 1 < needed) ? blocks[i + 1] : -1;
    }

    used_blocks_ += needed;
    used_data_blocks_ += needed;
    files_[entry.id] = entry;
    active_file_ids_.push_back(entry.id);

    res.success = true;
    res.file = entry;
    return res;
}

AllocationResult Disk::allocate_indexed(uint64_t size_bytes) {
    AllocationResult res;
    uint64_t data_needed = (size_bytes + block_size_bytes_ - 1) / block_size_bytes_;
    uint64_t pointers_per_index_block = block_size_bytes_ / POINTER_SIZE_BYTES;

    uint64_t index_needed = 1;
    uint64_t data_ptrs_per_chained_index = pointers_per_index_block;
    if (data_needed > pointers_per_index_block) {
        data_ptrs_per_chained_index = pointers_per_index_block - 1;
        index_needed = (data_needed + data_ptrs_per_chained_index - 1) / data_ptrs_per_chained_index;
    }

    uint64_t total_needed = data_needed + index_needed;
    res.blocks_needed = total_needed;
    res.free_blocks_available = free_blocks();

    if (res.free_blocks_available < total_needed) {
        res.success = false;
        res.external_fragmentation_failure = false;
        std::ostringstream oss;
        oss << "Espacio insuficiente en disco para asignacion indexada (requeridos: "
            << data_needed << " datos + " << index_needed << " indice = "
            << total_needed << " bloques, libres: " << res.free_blocks_available << ").";
        res.message = oss.str();
        return res;
    }

    std::vector<int> blocks = collect_free_blocks(total_needed);

    FileEntry entry;
    entry.id = next_file_id_++;
    entry.name = "archivo_" + std::to_string(entry.id);
    entry.size_bytes = size_bytes;
    entry.data_blocks = data_needed;
    entry.index_blocks = index_needed;
    entry.total_blocks = total_needed;
    entry.start_block = blocks[0];
    entry.end_block = blocks.back();
    entry.internal_frag_bytes = (data_needed * block_size_bytes_) - size_bytes;

    // index_needed son bloques indice
    for (uint64_t i = 0; i < index_needed; ++i) {
        int idx_blk = blocks[i];
        block_types_[idx_blk] = BlockType::INDEX;
        block_owners_[idx_blk] = entry.id;
        next_block_[idx_blk] = (i + 1 < index_needed) ? blocks[i + 1] : -1;
        index_block_entries_[idx_blk].clear();
    }

    // data_needed son bloques de datos
    uint64_t data_offset = index_needed;
    uint64_t cap = (index_needed == 1) ? pointers_per_index_block : data_ptrs_per_chained_index;
    for (uint64_t d = 0; d < data_needed; ++d) {
        int data_blk = blocks[data_offset + d];
        block_types_[data_blk] = BlockType::DATA;
        block_owners_[data_blk] = entry.id;
        next_block_[data_blk] = -1;

        uint64_t idx_pos = d / cap;
        int idx_blk = blocks[idx_pos];
        index_block_entries_[idx_blk].push_back(data_blk);
    }

    used_blocks_ += total_needed;
    used_data_blocks_ += data_needed;
    used_index_blocks_ += index_needed;
    files_[entry.id] = entry;
    active_file_ids_.push_back(entry.id);

    res.success = true;
    res.file = entry;
    return res;
}

void Disk::free_file_blocks(const FileEntry& entry) {
    if (config_.method == AllocationMethod::CONTIGUOUS) {
        for (uint64_t i = 0; i < entry.data_blocks; ++i) {
            uint64_t idx = static_cast<uint64_t>(entry.start_block) + i;
            block_types_[idx] = BlockType::FREE;
            block_owners_[idx] = -1;
            next_block_[idx] = -1;
        }
        used_blocks_ -= entry.data_blocks;
        used_data_blocks_ -= entry.data_blocks;
    } else if (config_.method == AllocationMethod::LINKED) {
        int curr = entry.start_block;
        uint64_t freed = 0;
        while (curr != -1) {
            int nxt = next_block_[curr];
            block_types_[curr] = BlockType::FREE;
            block_owners_[curr] = -1;
            next_block_[curr] = -1;
            curr = nxt;
            ++freed;
        }
        used_blocks_ -= freed;
        used_data_blocks_ -= freed;
    } else if (config_.method == AllocationMethod::INDEXED) {
        int idx_blk = entry.start_block;
        uint64_t freed_idx = 0;
        uint64_t freed_data = 0;
        while (idx_blk != -1) {
            int next_idx = next_block_[idx_blk];
            auto it = index_block_entries_.find(idx_blk);
            if (it != index_block_entries_.end()) {
                for (int data_blk : it->second) {
                    block_types_[data_blk] = BlockType::FREE;
                    block_owners_[data_blk] = -1;
                    next_block_[data_blk] = -1;
                    ++freed_data;
                }
                index_block_entries_.erase(it);
            }
            block_types_[idx_blk] = BlockType::FREE;
            block_owners_[idx_blk] = -1;
            next_block_[idx_blk] = -1;
            ++freed_idx;
            idx_blk = next_idx;
        }
        used_blocks_ -= (freed_idx + freed_data);
        used_data_blocks_ -= freed_data;
        used_index_blocks_ -= freed_idx;
    }
}

bool Disk::delete_random_file(uint64_t random_index, FileEntry& deleted_out) {
    if (active_file_ids_.empty()) {
        return false;
    }
    size_t pos = static_cast<size_t>(random_index % active_file_ids_.size());
    int file_id = active_file_ids_[pos];

    auto it = files_.find(file_id);
    if (it == files_.end()) {
        return false;
    }

    deleted_out = it->second;
    free_file_blocks(deleted_out);
    files_.erase(it);

    // eliminar en el vector de ID activos
    active_file_ids_[pos] = active_file_ids_.back();
    active_file_ids_.pop_back();
    return true;
}

AccessResult Disk::access_random_position(uint64_t random_file_index, uint64_t random_byte_seed) {
    AccessResult res;
    if (active_file_ids_.empty()) {
        return res;
    }

    size_t pos = static_cast<size_t>(random_file_index % active_file_ids_.size());
    int file_id = active_file_ids_[pos];
    const FileEntry& entry = files_.at(file_id);

    uint64_t byte_offset = random_byte_seed % entry.size_bytes;

    res.success = true;
    res.file_id = entry.id;
    res.file_name = entry.name;
    res.file_size_bytes = entry.size_bytes;
    res.logical_byte_offset = byte_offset;

    if (config_.method == AllocationMethod::CONTIGUOUS) {
        uint64_t logical_blk = byte_offset / block_size_bytes_;
        uint64_t in_blk_offset = byte_offset % block_size_bytes_;

        res.logical_block_index = logical_blk;
        res.offset_in_block = in_blk_offset;
        res.physical_block = entry.start_block + static_cast<int>(logical_blk);
        // acceso a disco para leer el bloque fisico
        res.accesses_required = 1;
    } else if (config_.method == AllocationMethod::LINKED) {
        uint64_t usable_per_block = block_size_bytes_ - POINTER_SIZE_BYTES;
        uint64_t logical_blk = byte_offset / usable_per_block;
        uint64_t in_blk_offset = byte_offset % usable_per_block;

        int curr = entry.start_block;
        uint64_t accesses = 1;
        for (uint64_t step = 0; step < logical_blk && curr != -1; ++step) {
            curr = next_block_[curr];
            ++accesses;
        }

        res.logical_block_index = logical_blk;
        res.offset_in_block = in_blk_offset;
        res.physical_block = curr;
        res.accesses_required = accesses;
    } else if (config_.method == AllocationMethod::INDEXED) {
        uint64_t logical_blk = byte_offset / block_size_bytes_;
        uint64_t in_blk_offset = byte_offset % block_size_bytes_;

        uint64_t pointers_per_index_block = block_size_bytes_ / POINTER_SIZE_BYTES;
        uint64_t cap = (entry.index_blocks == 1) ? pointers_per_index_block
                                                 : (pointers_per_index_block - 1);

        uint64_t chain_hops = logical_blk / cap;
        uint64_t slot_in_index = logical_blk % cap;

        int idx_blk = entry.start_block;
        uint64_t accesses = 1;
        for (uint64_t h = 0; h < chain_hops && idx_blk != -1; ++h) {
            idx_blk = next_block_[idx_blk];
            ++accesses;
        }

        int phys_blk = -1;
        auto it = index_block_entries_.find(idx_blk);
        if (it != index_block_entries_.end() && slot_in_index < it->second.size()) {
            phys_blk = it->second[slot_in_index];
            ++accesses;
        }

        res.logical_block_index = logical_blk;
        res.offset_in_block = in_blk_offset;
        res.index_block_used = idx_blk;
        res.physical_block = phys_blk;
        res.accesses_required = accesses;
    }

    return res;
}

FragmentationMetrics Disk::compute_fragmentation() const {
    FragmentationMetrics fm;
    fm.free_blocks = free_blocks();

    uint64_t current_run = 0;
    uint64_t max_run = 0;
    uint64_t segments = 0;

    for (uint64_t i = 0; i < total_blocks_; ++i) {
        if (block_types_[i] == BlockType::FREE) {
            if (current_run == 0) {
                ++segments;
            }
            ++current_run;
            if (current_run > max_run) {
                max_run = current_run;
            }
        } else {
            current_run = 0;
        }
    }

    
    fm.free_segments_count = segments;
    fm.largest_free_segment = max_run;

    if (config_.method == AllocationMethod::CONTIGUOUS) {
        if (fm.free_blocks == 0) {
            fm.external_frag_percent = 0.0;
        } else {
            // espacio libre que queda fuera del mayor segmento contiguo
            fm.external_frag_percent =
                (static_cast<double>(fm.free_blocks - fm.largest_free_segment) /
                 static_cast<double>(fm.free_blocks)) * 100.0;
        }
    } else {
        // asignacion enlazada e indexada no hay fragmentacion externa
        fm.external_frag_percent = 0.0;
    }

    uint64_t internal_total = 0;
    for (const auto& kv : files_) {
        internal_total += kv.second.internal_frag_bytes;
    }
    fm.internal_frag_bytes = internal_total;

    return fm;
}
