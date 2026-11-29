#include "disk.hpp"
#include "simulator.hpp"

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>

namespace {
Simulator* g_simulator_ptr = nullptr;

void signal_handler(int /*signum*/) {
    if (g_simulator_ptr != nullptr) {
        g_simulator_ptr->request_stop("interrupcion SIGINT");
    }
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool read_positive_uint64(const std::string& prompt, uint64_t& out_val) {
    while (true) {
        std::cout << prompt;
        std::string line;
        if (!std::getline(std::cin, line)) {
            return false;
        }
        // eliminar espacios en los extremos
        size_t first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            std::cout << "  error, debe ingresar un numero entero positivo\n";
            continue;
        }
        size_t last = line.find_last_not_of(" \t\r\n");
        line = line.substr(first, last - first + 1);

        if (line[0] == '-') {
            std::cout << "  error, el valor debe ser mayor a 0\n";
            continue;
        }

        std::istringstream iss(line);
        uint64_t val = 0;
        char extra = '\0';
        if (!(iss >> val) || (iss >> extra) || val == 0) {
            std::cout << "  error, entrada invalida ingrese un numero entero positivo\n";
            continue;
        }
        out_val = val;
        return true;
    }
}

bool read_allocation_method(AllocationMethod& out_method) {
    while (true) {
        std::cout << "Mecanismo de asignacion [1: Contigua | 2: Enlazada | 3: Indexada]: ";
        std::string line;
        if (!std::getline(std::cin, line)) {
            return false;
        }
        size_t first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            std::cout << "  error, seleccione 1 (contigua), 2 (enlazada) o 3 (indexada).\n";
            continue;
        }
        size_t last = line.find_last_not_of(" \t\r\n");
        std::string cleaned = to_lower(line.substr(first, last - first + 1));

        if (cleaned == "1" || cleaned == "contigua") {
            out_method = AllocationMethod::CONTIGUOUS;
            return true;
        }
        if (cleaned == "2" || cleaned == "enlazada") {
            out_method = AllocationMethod::LINKED;
            return true;
        }
        if (cleaned == "3" || cleaned == "indexada") {
            out_method = AllocationMethod::INDEXED;
            return true;
        }
        std::cout << "  error opcion invalida ingrese 1/contigua, 2/enlazada o 3/indexada.\n";
    }
}

bool parse_method_arg(const std::string& arg, AllocationMethod& out_method) {
    std::string cleaned = to_lower(arg);
    if (cleaned == "1" || cleaned == "contigua") {
        out_method = AllocationMethod::CONTIGUOUS;
        return true;
    }
    if (cleaned == "2" || cleaned == "enlazada") {
        out_method = AllocationMethod::LINKED;
        return true;
    }
    if (cleaned == "3" || cleaned == "indexada") {
        out_method = AllocationMethod::INDEXED;
        return true;
    }
    return false;
}

bool validate_config(const DiskConfig& cfg, std::string& error_msg) {
    constexpr uint64_t MAX_DISK_MB = 4096; // limite
    if (cfg.disk_size_mb == 0 || cfg.disk_size_mb > MAX_DISK_MB) {
        error_msg = "el tamano del disco debe estar entre 1 MB y 4096 MB.";
        return false;
    }
    uint64_t disk_kb = cfg.disk_size_mb * 1024ULL;
    if (cfg.block_size_kb == 0 || cfg.block_size_kb > disk_kb) {
        error_msg = "el tamano de bloque (KB) debe ser > 0 y <= tamano del disco (" +
                    std::to_string(disk_kb) + " KB).";
        return false;
    }
    if ((disk_kb / cfg.block_size_kb) < 2) {
        error_msg = "el disco debe contener al menos 2 bloques logicos.";
        return false;
    }
    if (cfg.min_file_kb == 0 || cfg.max_file_kb == 0) {
        error_msg = "los tamanos minimo y maximo de archivo deben ser mayores a 0 KB.";
        return false;
    }
    if (cfg.min_file_kb > cfg.max_file_kb) {
        error_msg = "el tamano minimo de archivo no puede ser mayor que el tamano maximo.";
        return false;
    }
    if (cfg.min_file_kb > disk_kb) {
        error_msg = "el tamano minimo de archivo pasa la capacidad total del disco.";
        return false;
    }
    return true;
}
}

int main(int argc, char* argv[]) {
    DiskConfig cfg;
    int create_interval = 2;
    int phase2_delay = 30;
    int delete_interval = 5;
    int access_interval = 5;

    if (argc == 6) {
        try {
            cfg.disk_size_mb = std::stoull(argv[1]);
            cfg.block_size_kb = std::stoull(argv[2]);
            if (!parse_method_arg(argv[3], cfg.method)) {
                std::cerr << "error, metodo invalido: " << argv[3]
                          << " (use contigua, enlazada o indexada).\n";
                return 1;
            }
            cfg.min_file_kb = std::stoull(argv[4]);
            cfg.max_file_kb = std::stoull(argv[5]);
        } catch (const std::exception&) {
            std::cerr << "error, argumentos numericos invalidos.\n";
            std::cerr << "Uso: " << argv[0]
                      << " <disco_MB> <bloque_KB> <contigua|enlazada|indexada> <min_KB> <max_KB>\n";
            return 1;
        }
        std::string err;
        if (!validate_config(cfg, err)) {
            std::cerr << "[Error] " << err << "\n";
            return 1;
        }
    } else if (argc != 1) {
        std::cerr << "Uso interactivo : " << argv[0] << "\n";
        std::cerr << "Uso por flags   : " << argv[0]
                  << " <disco_MB> <bloque_KB> <contigua|enlazada|indexada> <min_KB> <max_KB>\n";
        return 1;
    } else {
        std::cout << "Simulador de gestion de almacenamiento segundario\n";

	while (true) {
            if (!read_positive_uint64("Tamano del disco (en MB, ej. 2): ", cfg.disk_size_mb)) {
                return 0;
            }
            if (!read_positive_uint64("Tamano de cada bloque (en KB, ej. 4): ", cfg.block_size_kb)) {
                return 0;
            }
            if (!read_allocation_method(cfg.method)) {
                return 0;
            }
            if (!read_positive_uint64("Tamano minimo de archivo (en KB, ej. 16): ", cfg.min_file_kb)) {
                return 0;
            }
            if (!read_positive_uint64("Tamano maximo de archivo (en KB, ej. 128): ", cfg.max_file_kb)) {
                return 0;
            }

            std::string err;
            if (validate_config(cfg, err)) {
                uint64_t disk_kb = cfg.disk_size_mb * 1024ULL;
                if (disk_kb % cfg.block_size_kb != 0) {
                    std::cout << "  aviso, el disco (" << disk_kb
                              << " KB) no es multiplo exacto del bloque (" << cfg.block_size_kb
                              << " KB). Se utilizaran " << (disk_kb / cfg.block_size_kb)
                              << " bloques completos.\n";
                }
                if (cfg.max_file_kb > disk_kb) {
                    std::cout << "  aviso, el tamano maximo (" << cfg.max_file_kb
                              << " KB) supera el disco (" << disk_kb
                              << " KB); si se genera un archivo mayor al disco, la simulacion terminara.\n";
                }
                break;
            }
            std::cout << "\n  error de validacion" << err
                      << "\n  ingrese los parametros denuevo\n\n";
        }
    }

    Simulator sim(cfg, create_interval, phase2_delay, delete_interval, access_interval);
    g_simulator_ptr = &sim;
    std::signal(SIGINT, signal_handler);

    sim.run();

    g_simulator_ptr = nullptr;
    return 0;
}

