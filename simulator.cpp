#include "simulator.hpp"

#include <iomanip>
#include <iostream>
#include <thread>

Simulator::Simulator(const DiskConfig& config,
                     int create_interval_sec,
                     int phase2_delay_sec,
                     int delete_interval_sec,
                     int access_interval_sec)
    : disk_(config),
      create_interval_sec_(create_interval_sec),
      phase2_delay_sec_(phase2_delay_sec),
      delete_interval_sec_(delete_interval_sec),
      access_interval_sec_(access_interval_sec),
      rng_(std::random_device{}()) {}

void Simulator::request_stop(const std::string& reason) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!stop_requested_) {
        stop_requested_ = true;
        stats_.termination_reason = reason;
        cv_.notify_all();
    }
}

bool Simulator::wait_interruptible(int seconds) {
    std::unique_lock<std::mutex> lock(mtx_);
    return !cv_.wait_for(lock, std::chrono::seconds(seconds),
                         [this]() { return stop_requested_; });
}

double Simulator::elapsed_seconds_locked() const {
    auto now = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(now - start_time_).count();
}

void Simulator::record_fragmentation_locked() {
    FragmentationMetrics fm = disk_.compute_fragmentation();
    stats_.frag_samples++;
    stats_.frag_percent_sum += fm.external_frag_percent;
    if (fm.external_frag_percent > stats_.max_frag_percent) {
        stats_.max_frag_percent = fm.external_frag_percent;
    }
}

void Simulator::creator_loop() {
    std::uniform_int_distribution<uint64_t> size_dist(
        disk_.config().min_file_kb, disk_.config().max_file_kb);

    while (true) {
        if (!wait_interruptible(create_interval_sec_)) {
            break;
        }

        std::lock_guard<std::mutex> lock(mtx_);
        if (stop_requested_) {
            break;
        }

        uint64_t file_size_kb = size_dist(rng_);
        AllocationResult res = disk_.create_file(file_size_kb);
        double t = elapsed_seconds_locked();

        if (!res.success) {
            record_fragmentation_locked();
            std::cout << "\n[t=" << std::fixed << std::setprecision(1) << t
                      << "s] [FIN] Fallo al crear archivo de " << file_size_kb << " KB: "
                      << res.message << "\n";
            stop_requested_ = true;
            stats_.termination_reason = res.message;
            cv_.notify_all();
            break;
        }

        stats_.files_created++;
        record_fragmentation_locked();
        FragmentationMetrics fm = disk_.compute_fragmentation();

        std::cout << "[t=" << std::fixed << std::setprecision(1) << t
                  << "s] [CREAR] " << res.file.name
                  << " | Tamano: " << file_size_kb << " KB"
                  << " | Bloques: " << res.file.total_blocks;
        if (disk_.method() == AllocationMethod::INDEXED) {
            std::cout << " (" << res.file.data_blocks << " datos + "
                      << res.file.index_blocks << " indice)";
        } else if (disk_.method() == AllocationMethod::CONTIGUOUS) {
            std::cout << " (rango [" << res.file.start_block << ".."
                      << res.file.end_block << "])";
        } else {
            std::cout << " (inicio: blk " << res.file.start_block
                      << ", fin: blk " << res.file.end_block << ")";
        }
        std::cout << " | Uso: " << disk_.used_blocks() << "/" << disk_.total_blocks()
                  << " | Frag.Ext: " << std::setprecision(2) << fm.external_frag_percent
                  << "%\n";
    }
}

void Simulator::deleter_loop() {
    if (!wait_interruptible(phase2_delay_sec_)) {
        return;
    }

    while (true) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (stop_requested_) {
                break;
            }

            FileEntry deleted;
            double t = elapsed_seconds_locked();
            if (disk_.delete_random_file(rng_(), deleted)) {
                stats_.files_deleted++;
                record_fragmentation_locked();
                FragmentationMetrics fm = disk_.compute_fragmentation();

                std::cout << "[t=" << std::fixed << std::setprecision(1) << t
                          << "s] [ELIMINAR] " << deleted.name
                          << " (" << (deleted.size_bytes / 1024ULL) << " KB)"
                          << " | Liberados: " << deleted.total_blocks << " bloques"
                          << " | Libres: " << disk_.free_blocks() << "/" << disk_.total_blocks()
                          << " | Huecos: " << fm.free_segments_count
                          << " | Frag.Ext: " << std::setprecision(2)
                          << fm.external_frag_percent << "%\n";
            } else {
                std::cout << "[t=" << std::fixed << std::setprecision(1) << t
                          << "s] [ELIMINAR] No hay archivos activos para eliminar.\n";
            }
        }

        if (!wait_interruptible(delete_interval_sec_)) {
            break;
        }
    }
}

void Simulator::accessor_loop() {
    if (!wait_interruptible(phase2_delay_sec_)) {
        return;
    }

    while (true) {
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (stop_requested_) {
                break;
            }

            double t = elapsed_seconds_locked();
            AccessResult acc = disk_.access_random_position(rng_(), rng_());
            if (acc.success) {
                stats_.total_access_ops++;
                stats_.total_disk_accesses += acc.accesses_required;

                std::cout << "[t=" << std::fixed << std::setprecision(1) << t
                          << "s] [ACCESO] " << acc.file_name
                          << " | Pos.Logica: byte " << acc.logical_byte_offset
                          << " (bloque logico " << acc.logical_block_index
                          << ", offset " << acc.offset_in_block << " B)"
                          << " -> Bloque Fisico: " << acc.physical_block;
                if (disk_.method() == AllocationMethod::INDEXED) {
                    std::cout << " (via blk indice " << acc.index_block_used << ")";
                }
                std::cout << " | Accesos: " << acc.accesses_required << "\n";
            } else {
                std::cout << "[t=" << std::fixed << std::setprecision(1) << t
                          << "s] [ACCESO] No hay archivos activos para acceder.\n";
            }
        }

        if (!wait_interruptible(access_interval_sec_)) {
            break;
        }
    }
}

void Simulator::run() {
    start_time_ = std::chrono::steady_clock::now();

    std::cout << " iniciando\n";

    std::cout << " Mecanismo          : " << Disk::method_to_string(disk_.method()) << "\n";
    std::cout << " Tamano del disco   : " << disk_.config().disk_size_mb << " MB ("
              << (disk_.config().disk_size_mb * 1024ULL) << " KB)\n";
    std::cout << " Tamano de bloque   : " << disk_.config().block_size_kb << " KB ("
              << disk_.block_size_bytes() << " bytes)\n";
    std::cout << " Total de bloques   : " << disk_.total_blocks() << "\n";
    std::cout << " Rango de archivos  : [" << disk_.config().min_file_kb << " KB, "
              << disk_.config().max_file_kb << " KB]\n";
    std::cout << " Tamano de puntero  : " << Disk::POINTER_SIZE_BYTES << " bytes\n";
    std::cout << " Eventos            : Creacion c/" << create_interval_sec_
              << "s | Eliminacion y Acceso c/" << delete_interval_sec_
              << "s desde t=" << phase2_delay_sec_ << "s\n";
    std::cout << "--------------------------------------------------\n\n";

    std::thread t_creator(&Simulator::creator_loop, this);
    std::thread t_deleter(&Simulator::deleter_loop, this);
    std::thread t_accessor(&Simulator::accessor_loop, this);

    t_creator.join();
    t_deleter.join();
    t_accessor.join();

    stats_.elapsed_seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - start_time_).count();

    print_final_statistics();
}

void Simulator::print_final_statistics() const {
    FragmentationMetrics fm = disk_.compute_fragmentation();
    double utilization_pct = (disk_.total_blocks() > 0)
        ? (static_cast<double>(disk_.used_blocks()) / static_cast<double>(disk_.total_blocks())) * 100.0
        : 0.0;
    double avg_frag = (stats_.frag_samples > 0)
        ? (stats_.frag_percent_sum / static_cast<double>(stats_.frag_samples))
        : 0.0;


    std::cout << " Estadisticas\n";

    std::cout << " Mecanismo utilizado       : " << Disk::method_to_string(disk_.method()) << "\n";
    std::cout << " Duracion total            : " << std::fixed << std::setprecision(2)
              << stats_.elapsed_seconds << " s\n";
    std::cout << " Motivo de termino         : " << stats_.termination_reason << "\n";
    std::cout << "------------------------------------------------------------\n";
    std::cout << " UTILIZACION DEL DISCO\n";
    std::cout << "   Bloques totales         : " << disk_.total_blocks() << "\n";
    std::cout << "   Bloques ocupados        : " << disk_.used_blocks()
              << " (" << std::setprecision(2) << utilization_pct << "%)\n";
    std::cout << "     - Bloques de datos    : " << disk_.used_data_blocks() << "\n";
    std::cout << "     - Bloques indice      : " << disk_.used_index_blocks() << "\n";
    std::cout << "   Bloques libres          : " << disk_.free_blocks() << "\n";
    std::cout << "   Espacio utilizado       : "
              << (disk_.used_blocks() * disk_.config().block_size_kb) << " KB / "
              << (disk_.total_blocks() * disk_.config().block_size_kb) << " KB\n";
    std::cout << "------------------------------------------------------------\n";
    std::cout << " ARCHIVOS\n";
    std::cout << "   Archivos creados        : " << stats_.files_created << "\n";
    std::cout << "   Archivos eliminados     : " << stats_.files_deleted << "\n";
    std::cout << "   Archivos activos al fin : " << disk_.active_file_count() << "\n";
    std::cout << "------------------------------------------------------------\n";
    std::cout << " FRAGMENTACION\n";
    std::cout << "   Fragmentacion externa   : " << std::setprecision(2)
              << fm.external_frag_percent << "% (al finalizar)\n";
    std::cout << "   Frag. externa promedio  : " << avg_frag << "%\n";
    std::cout << "   Frag. externa maxima    : " << stats_.max_frag_percent << "%\n";
    std::cout << "   Huecos libres totales   : " << fm.free_segments_count << "\n";
    std::cout << "   Mayor hueco contiguo    : " << fm.largest_free_segment
              << " bloques (" << (fm.largest_free_segment * disk_.config().block_size_kb) << " KB)\n";
    std::cout << "   Fragmentacion interna   : " << fm.internal_frag_bytes
              << " bytes (" << std::setprecision(2)
              << (static_cast<double>(fm.internal_frag_bytes) / 1024.0) << " KB)\n";
    std::cout << "------------------------------------------------------------\n";
    std::cout << " ACCESOS LOGICOS\n";
    std::cout << "   Operaciones de acceso   : " << stats_.total_access_ops << "\n";
    std::cout << "   Total accesos a bloques : " << stats_.total_disk_accesses << "\n";
    if (stats_.total_access_ops > 0) {
        double avg_acc = static_cast<double>(stats_.total_disk_accesses) /
                         static_cast<double>(stats_.total_access_ops);
        std::cout << "   Promedio de accesos     : " << std::setprecision(2)
                  << avg_acc << " accesos/busqueda\n";
    } else {
        std::cout << "   Promedio de accesos     : N/A (finalizo antes de iniciar accesos a los "
                  << phase2_delay_sec_ << "s)\n";
    }
    std::cout << "------------------------------------------------------------\n";
}
