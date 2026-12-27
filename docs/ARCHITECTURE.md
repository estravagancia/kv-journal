# Arquitectura — kv-journal

Estado del documento: 26-12-2026. Describe lo que existe en el repositorio; lo que
falta está en `STATUS.md`.

## Capas

1. **API pública (original, MIT-0)**
   - `include/kv_journal/kv_journal.hpp`: tipos propios (`Token`, `ImageKey`,
     `KvLayer`, `Checkpoint`, `Snapshot`, `Identity`, `Error`, `Status`,
     `DiskCache`). Nada de `strata::core::*` aparece en la superficie pública.
   - `src/kv_journal.cpp`: adaptador entre la API pública y la implementación
     extraída. Copia datos hacia/desde los tipos internos y expone operaciones
     de fichero y de caché en disco.
2. **Implementación extraída de Strata (MIT de Strata)**
   - `src/internal/` (hasta el 27-12-2026 estaba en `include/strata/`, y sus espacios
     eran `strata::{core,kernels,artifact}`; hoy no se instala) y `src/conversation_file.cpp`:
     serialización y validación
     de ficheros de sesión (formato v1 y v2 con `row_base` por capa K/V),
     buffers de checkpoint, caché en disco con índice versionado (`STKVIX`,
     `STKVIX2`), segmentos de journal, merge de cadenas, recuperación al
     abrir y helpers de geometría/memoria.
   - Licencia y procedencia: `LICENSES/Strata-MIT.txt`, `NOTICE.md`.
   - Modificaciones locales sobre lo extraído (siguen bajo MIT):
     `conversation_disk.hpp::recover()` omite y conserva en disco las entradas
     de otra compatibilidad en vez de borrarlas; `conversation_disk_async.hpp`
     escribe un manifiesto durable de la transferencia pendiente y
     `conversation_disk.hpp::recover_staging()` la valida y compromete al
     reabrir (F4).
3. **Pruebas y herramientas (originales, MIT-0)**
   - `src/kv_journal_*_test.cpp`: API pública, caché en disco, flujo tipo
     consumidor Strata, cadena máxima y solape de página, namespaces, «no usar
     ≠ eliminar».
   - `src/conversation_*_test.cpp`, `src/session_save_reclaim_test.cpp`:
     pruebas heredadas de la extracción F0.
   - `examples/roundtrip.cpp`: ejemplo compilable de escritura/lectura.
   - `tools/chain_cost.cpp`: sonda de coste de restauración por segmentos.

## Flujo de una entrada en disco

- `DiskCache::open(root, options)` crea/usa el directorio de la caché, toma un
  lock exclusivo del proceso sobre el directorio y, si `persistent` está
  activo, lee y valida el índice de las entradas.
- `store`: escribe una imagen completa (un fichero por stage) de forma atómica;
  si la caché es persistente y la conversación ya está contenida, no reescribe.
- `append`: añade un segmento delta por stage a una entrada existente, con
  `row_base`/`cells` por stage, renombrando los ficheros y reescribiendo el
  índice v2. Cualquier fallo ANTES del rename del índice deja la cadena anterior
  intacta (memoria restaurada, segmentos nuevos eliminados). Para el fallo de la
  sincronización del directorio DESPUÉS del rename del índice la política es
  fail-closed: al reabrir, la entrada medio-publicada se descarta entera
  (seguro, la caché es regenerable) — nunca una cadena mezclada. En el backlog
  de v0.2 (TODO.md) está darle un resultado publicado/durable como el del
  publicador de ficheros, para no pagar ese descarte.
- Límites de la cadena: 32 segmentos por stage (base incluida), deltas totales
  ≤ mitad de los bytes de la base y presupuesto de estimación reservado. Al
  superarlos, la operación se rechaza y el consumidor compacta con un `store`
  completo extendido.
- Reaparición tras reinicio: `recover()` valida índice, segmentos y tamaños;
  entradas incompatibles con la compatibilidad actual se omiten y se quedan en
  disco; entradas corruptas o con ficheros no comprometidos se descartan según
  la política fail-closed existente. Ficheros de segmentos no listados en el
  índice se eliminan (escritura cortada antes de reescribir el índice).
- Aislamiento: `Options::name_space` desplaza la caché a
  `<root>/namespaces/<nombre>` con su propio lock, índice y entradas.

## Qué no está aquí

- El motor (`generate.cpp`), la GPU, el modelo y la política de captura de
  segmentos del engine no se incluyen en este repositorio.
- La clave de caché por argv/exe/entorno/GPU vive en el motor; aquí la
  identidad la aporta el consumidor (`Identity{model, config}` y
  `Options::compatibility`).
- La API pública materializa los buffers K/V en vectores; el motor restaura
  con lectores respaldados por fichero. Por eso las medidas de
  `docs/measurements/` son de la biblioteca, no del motor.
