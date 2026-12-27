# API pública — `kv_journal/kv_journal.hpp`

Cabecera: `include/kv_journal/kv_journal.hpp`. Compilación C++20. Sin
dependencias del motor ni de GPU. Estado del proyecto a efectos de esta API:
repositorio público publicado (tags `v0.*`, serie actual `v0.3.x`), versión de paquete 0.3.x;
la validación externa independiente (compilación limpia en una máquina ajena)
sigue pendiente; y NO se declaran aún garantías de compatibilidad de API
estable: puede cambiar hasta una 1.0 que se anuncie como tal.

## Tipos

- `Token = int32_t`.
- `ImageKey{int64_t start; uint64_t hash;}`: imagen anclada en una posición.
- `KvLayer`: cabecera de una capa K/V (`format`, `cells`, `heads`, `head_dim`,
  `page_size`, `pooled_rows`, `idx_dim`, `row_base`) y buffers `k`, `v`,
  `k_scale`, `v_scale`, `pooled`. `row_base` es 0 en una imagen completa y la
  fila base del delta en un segmento.
- `Checkpoint`: `ids`, `imgs`, `gdn`, `ple`, `tails`, `dead`, `block_pos`,
  `used`, `shared`. `shared=true` marca un prefijo **compartido por más de una
  conversación** (el fin del system prompt, un documento del que cuelgan muchas
  preguntas): al guardar, la biblioteca prefiere esa frontera a un checkpoint más
  profundo que solo sirve a la conversación que lo generó. Es una marca de
  ejecución, como el `pin` del motor: **no se escribe en disco**; lo que queda es la
  frontera que eligió. Para un conjunto acotado de fronteras por entrada usa
  `Snapshot::shared_prefixes` (punto siguiente).
  Comportamiento fijado por test: `kv_journal_prefix_test`.
- `Snapshot::shared_prefixes`: longitudes de prefijos compartidos con **otras**
  conversaciones (cada una es prefijo de `live.ids`). El índice solo guarda las longitudes,
  así que el coste es 8 B por frontera. `best()` devuelve la frontera más larga que quepa en
  la consulta y se restaura con `merged_chain(cache, serial, id, out, err, to_rows=n)`.
  `Options::max_shared_prefixes` (16) y `Options::min_shared_spacing` (1024) deciden cuáles
  se conservan (siempre la más profunda; luego la siguiente al menos `min_shared_spacing`
  por debajo, hasta `max_shared_prefixes`). Sin fronteras, el índice conserva los bytes
  v1/v2; con ellas usa `STKVIX3`/`STKVIX4`, que las versiones `v0.1.*` no saben leer.
- `Snapshot`: `geometry` (18 enteros), `layer_lo`, `layer_hi`, `live`
  (checkpoint más reciente), `checkpoints`, `kv` (capas principales y luego la
  de borrador), `cvec`, y `stage_images` (stages adicionales escritos como
  ficheros aparte).
  `layer_lo`/`layer_hi` son metadatos **opacos para la biblioteca**: se escriben
  y se leen sin contrastarlos con `kv.size()`. Un consumidor puede capturar un
  subconjunto de capas bajo un rango más ancho (el motor real usa
  `layer_lo=0, layer_hi=48` con solo 13 capas); la API pública no ofrece
  validarlos: el motor los contrasta al leer con su `limits.layer_range`
  (capa interna). Fijado por `kv_journal_contracts_test`.
- `Identity{model, config}`: identidad de contenido aportada por el
  consumidor. Un fichero o entrada con otra identidad no se usa.
- `Error{ none, invalid, storage, memory, io }` y `Status{error, published,
  dir_flush_unsupported}`. `error_name(Error)` devuelve el nombre.

## Funciones de fichero

```cpp
bool write_snapshot(const std::string& path, const Snapshot& snapshot,
                    const Identity& identity, std::string& error,
                    size_t* bytes = nullptr, Status* status = nullptr);
bool read_snapshot(const std::string& path, const Identity& identity,
                   Snapshot& out, std::string& error,
                   size_t* bytes = nullptr, Status* status = nullptr);
bool merge_segments(Snapshot& merged, std::vector<Snapshot> segments,
                    std::string& error);
```

- `write_snapshot`: escritura atómica (temporal + flush + rename). En fallo
  `out` no existe o el fichero anterior no se toca; si el fallo llega después
  del rename, `Status::published` lo indica.
- `read_snapshot`: valida formato, identidad y payload; solo sustituye `out` si
  todo es correcto. Los hashes detectan corrupción accidental, no autentican:
  restaura solo ficheros de confianza.
- `merge_segments`: une una imagen base y sus deltas en una imagen completa;
  exige la misma identidad/geometría, cadenas contiguas y `page_size ==
  idx_block` (geometría del motor). Cualquier desajuste se rechaza con error;
  no restaura datos incorrectos. Los segmentos posteriores mandan sobre las
  filas solapadas.

## Caché en disco: `DiskCache`

```cpp
struct Options {
    uint64_t budget = 0;          // 0 o root vacío: caché deshabilitada
    int64_t min_tokens = 0;
    bool persistent = false;      // índice y entradas sobreviven al reinicio
    uint64_t compatibility = 0;   // modelo/build/configuración del consumidor
    uint64_t max_tokens = 1048576;
    std::string name_space;       // aislamiento bajo <root>/namespaces/<nombre>
};
```

- `open(root, options, error)`: requiere Linux; el directorio debe ser propio
  sin escritura de grupo/otros y el lock es exclusivo por directorio. Devuelve
  true sin hacer nada si `root` está vacío o `budget == 0` (con `root` vacío
  el namespace se valida pero no se aplica: no se crea subdirectorio).
  Nombres de namespace válidos: letras, dígitos, `.`, `_`, `-`; no `.` ni `..`.
- `close()`, `is_open()`, `enabled()`, `wants(tokens)`, `bytes()`, `size()`.
- `store(snapshot, identity, estimate, error, mirror = true)`: imagen completa
  (un fichero por stage) con presupuesto `estimate`; si la caché es persistente
  y la conversación ya está contenida, no reescribe. También es la ruta de
  compactación: al escribir una conversación extendida se eliminan las
  entradas antiguas cubiertas.
- `append(base_serial, from_tokens, rows, delta, identity, estimate, error,
  mirror = true)`: añade un delta por stage a la entrada `base_serial`.
  `rows` lleva un par `(row_base, cells)` por stage. `from_tokens` debe ser la
  longitud actual de la entrada; `rows[k].first` debe ser
  `ceil(from_tokens/4)*4` o esa cantidad menos 4; los stages deben coincidir
  en extensión. Rechaza si la cadena ya tiene 32 segmentos, si los deltas
  superan la mitad de la base, si la reserva no cabe o si la entrada no es
  extensible.
- `best(ids, imgs, cvec) -> Match{serial, tokens, live}`: prefijo más largo cacheado;
  `live` indica si viene del estado vivo o de un checkpoint. Recorre el estado vivo
  **y** los checkpoints guardados de cada entrada y se queda con la coincidencia más
  larga (`conversation_disk.hpp:125-141`). El estado vivo exige que `ids` sea
  estrictamente más largo que su prefijo; un checkpoint guardado más corto sí puede
  casar con una consulta de la misma longitud que el vivo. Sondeado el 27-12
  (`/tmp/opencode/kvj-prefix-probe.cpp`): una consulta igual al prefijo vivo matchea
  contra el checkpoint de 16; si la entrada solo guarda la frontera 16, una consulta que
  comparte 8 no matchea. Qué fronteras se guardan: `docs/PREFIX-REUSE.md`.
  `cvec` **debe coincidir** con el `Snapshot.cvec` con que se guardó la entrada
  (`true` por defecto): con la bandera contraria nunca matchea, ni en el mismo
  proceso ni tras reopen. Es el gate `e.cvec != cvec` de la capa de disco.
- `find(serial) -> optional<Entry>`: metadatos, ids vivos, imágenes, si es
  journal (`chain` no vacía), `chain` por stage con `(row_base, cells, bytes)`.
- `segment_path(serial, stage, index)`: ruta del fichero del segmento
  (`index 0` es la base). Vacía si el serial o el stage no existen.
- `read_chain(cache, serial, identity, segments_by_stage, error)`: lee los
  segmentos de la cadena de una entrada en orden (base primero, luego deltas),
  agrupados por stage. Una entrada no-journal devuelve un único stage con su
  segmento base. `segments_by_stage` solo se reemplaza en éxito.
- `merged_chain(cache, serial, identity, merged, error, to_rows = -1)`: restaura
  la entrada como una imagen completa, fusionando cada stage (el stage 0 es el
  cuerpo; los demás vuelven en `stage_images`). Con `to_rows` positivo recorta
  las filas KV a ese número (reuso de prefijos parciales entre sesiones): solo
  filas completas — si un buffer no es múltiplo de filas, la llamada falla con
  error claro; `pooled` se recorta a `to_rows / page_size` filas del indexador.
  `merged` solo se reemplaza en éxito. Materializa buffers en RAM; la ruta de
  lectura por bloques queda como optimización futura tras la misma firma.
- `touch(serial)`, `erase(serial, reason)`, `clear()`, `guard(serial)`,
  `unguard()`: LRU y protección frente a eviction.
- Una entrada de otra `compatibility` no se indexa, pero **no se borra**: se
  deja intacta en disco para el build que la escribió y se reserva su serial
  para que las entradas nuevas no colisionen.

## Ejemplo mínimo

Ver `examples/roundtrip.cpp`:

```cpp
#include "kv_journal/kv_journal.hpp"

kv_journal::Snapshot s;
s.live.ids = {1, 2, 3, 4};
s.live.gdn = {1, 2, 3, 4};
kv_journal::Identity id{1, 1};
std::string error;
size_t bytes = 0;
if (!kv_journal::write_snapshot("snapshot.bin", s, id, error, &bytes)) {
    // error contiene el motivo
}
```
