# Tarea N° 3 — Sistemas Operativos: Simulador de Gestión de Almacenamiento Secundario

Universidad Diego Portales — Escuela de Informática y Telecomunicaciones  
Semestre 2026-2  

**Integrantes:**
- Nombre Integrante 1 (`correo1@mail.udp.cl`)
- Nombre Integrante 2 (`correo2@mail.udp.cl`) *(eliminar si es individual)*

**Enlace al video demostrativo:** `<PEGAR_AQUI_LINK_YOUTUBE_O_DRIVE>`

---

## 1. Descripción general

Este programa simula en memoria la gestión de almacenamiento secundario de un sistema operativo mediante tres mecanismos clásicos de asignación de bloques:

1. **Asignación Contigua**
2. **Asignación Enlazada**
3. **Asignación Indexada**

El disco se divide lógicamente en bloques de tamaño fijo y se ejecutan eventos concurrentes mediante hilos POSIX (`-lpthread`) sincronizados con `std::mutex` y `std::condition_variable`:

- **Cada 2 segundos:** creación simulada de un archivo con tamaño aleatorio dentro del rango `[min_KB, max_KB]`.
- **Desde los 30 segundos, cada 5 segundos:** eliminación de un archivo elegido aleatoriamente, liberando todos sus bloques asignados.
- **Desde los 30 segundos, cada 5 segundos:** simulación de acceso a una posición lógica aleatoria de un archivo activo, calculando su bloque físico y el costo en accesos a disco.
- **Término automático:** la simulación finaliza cuando no existe espacio libre suficiente o, en asignación contigua, cuando la fragmentación externa impide ubicar el archivo en bloques consecutivos. Al finalizar se muestran las estadísticas completas.

---

## 2. Estructura del repositorio

```text
.
├── main.cpp        # Lectura y validación de parámetros de entrada, manejo de señales y punto de entrada
├── disk.hpp        # Definición de estructuras del disco lógico, archivos, resultados y métricas
├── disk.cpp        # Implementación de asignación contigua, enlazada, indexada, accesos y fragmentación
├── simulator.hpp   # Interfaz del motor concurrente de eventos periódicos y estadísticas
├── simulator.cpp   # Hilos de creación, eliminación y acceso; sincronización y reporte final
├── Makefile        # Automatización de compilación con flags estrictos
├── .gitignore      # Exclusión de binarios y archivos temporales
└── README.md       # Documentación del proyecto
```

---

## 3. Requisitos y compilación (Ambiente UNIX / WSL)

Requiere `g++` con soporte para C++17 y soporte de hilos `pthread` en un entorno UNIX (Linux o WSL con Ubuntu).

### Compilación directa (comando de la rúbrica)
```bash
g++ -Wall -Wextra -std=c++17 main.cpp disk.cpp simulator.cpp -o simulador -lpthread
```

### Compilación con `make`
```bash
make
```

Para limpiar archivos compilados:
```bash
make clean
```

---

## 4. Ejecución y parámetros

### Modo interactivo (por defecto)
```bash
./simulador
```
El programa solicitará y validará por entrada estándar:
1. **Tamaño del disco (MB):** entero positivo entre 1 y 4096 MB.
2. **Tamaño de cada bloque (KB):** entero positivo menor o igual al tamaño del disco (en KB), garantizando al menos 2 bloques totales.
3. **Mecanismo de asignación:** `1` / `contigua`, `2` / `enlazada`, o `3` / `indexada`.
4. **Tamaño mínimo de archivo (KB):** entero positivo menor o igual al tamaño del disco.
5. **Tamaño máximo de archivo (KB):** entero positivo mayor o igual al tamaño mínimo.

### Modo rápido por argumentos de línea de comandos (opcional)
```bash
./simulador <disco_MB> <bloque_KB> <contigua|enlazada|indexada> <min_KB> <max_KB>
```

### Ejemplos recomendados para pruebas y demostración
Los siguientes parámetros permiten superar los 30 segundos para observar creaciones, eliminaciones, accesos y término en ~45–90 segundos:

- **Asignación contigua (se observa fragmentación externa y término):**
  ```bash
  ./simulador 2 4 contigua 40 160
  ```
- **Asignación enlazada (se observa overhead de punteros y accesos crecientes):**
  ```bash
  ./simulador 2 4 enlazada 40 160
  ```
- **Asignación indexada (se observa uso de bloques índice y accesos de costo constante):**
  ```bash
  ./simulador 2 4 indexada 40 160
  ```

---

## 5. Funciones implementadas y decisiones de diseño

### Representación lógica del disco (`Disk`)
- El disco se modela mediante arreglos indexados por número de bloque (`0 .. N-1`): `block_types_` (`FREE`, `DATA`, `INDEX`), `block_owners_` (ID del archivo dueño o `-1`) y `next_block_` (puntero al bloque siguiente).
- Los archivos activos se almacenan en una tabla hash (`files_`) junto a un vector auxiliar (`active_file_ids_`) que permite seleccionar y eliminar archivos aleatorios en tiempo $O(1)$.

### Tamaño de puntero y sobrecarga (overhead)
- Se definió un tamaño de puntero fijo de **4 bytes** (`POINTER_SIZE_BYTES = 4`, direccionamiento de 32 bits).
- **Asignación Contigua:** utiliza política **First-Fit** (primer hueco contiguo suficiente). No agrega overhead por bloque. El acceso a un byte lógico $b$ calcula `bloque_fisico = bloque_inicial + floor(b / tam_bloque)` con costo de **1 acceso** a disco.
- **Asignación Enlazada:** cada bloque reserva 4 bytes para apuntar al siguiente bloque, dejando `tam_bloque_bytes - 4` bytes útiles para datos. El número de bloques requeridos es `ceil(tam_archivo / bytes_utiles)`. El acceso lógico recorre la lista enlazada desde `start_block` hasta el bloque lógico `k`, requiriendo **k + 1 accesos**.
- **Asignación Indexada:** cada bloque índice almacena hasta `tam_bloque_bytes / 4` punteros. Si un archivo requiere más bloques de datos que los que caben en un bloque índice, se aplica **encadenamiento de bloques índice** (el último puntero enlaza al siguiente bloque índice). El acceso lee primero el/los bloque(s) índice y luego el bloque de datos, costando **2 accesos** en un nivel (`1 + saltos_indice + 1` si está encadenado).

### Métrica de fragmentación externa
- En **asignación contigua**, se mide en cada evento como:
  $$\text{Fragmentación Externa (\%)} = \frac{\text{Bloques Libres Totales} - \text{Mayor Hueco Contiguo}}{\text{Bloques Libres Totales}} \times 100$$
  Además se registran el promedio histórico, el máximo alcanzado y la cantidad de huecos libres.
- En **asignación enlazada e indexada**, la fragmentación externa es **0%**, dado que cualquier bloque libre disperso en el disco puede asignarse sin requerir contigüidad. De forma complementaria se reporta la fragmentación interna (bytes sobrantes en el último bloque de cada archivo).

### Concurrencia y sincronización (`Simulator`)
- Se lanzan tres hilos independientes (`creator_loop`, `deleter_loop`, `accessor_loop`) sincronizados sobre un único `std::mutex` para garantizar consistencia entre el estado del disco, las estadísticas y la salida por consola.
- Las esperas temporales utilizan `std::condition_variable::wait_for`, lo que permite que al detectarse la condición de término (o `SIGINT`), los tres hilos despierten y finalicen de forma inmediata sin bloqueos residuales.
