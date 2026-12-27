# OBJETIVO B — independencia de `strata::core` (B0: inventario y decisión de formato)

Documento de diseño local del repo (ES autoritativo). Fecha: 27-12-2026.
Plan que lo ejecuta: `~/.opencode/plan/2026-12-27-kv-journal-cierre-v0.2-y-objetivo-B.md`.
Motivación registrada en `docs/INTEGRATION-EXERCISE.md` (hallazgo 1) y
`~/kv-journal-strata-integration/WIRING-DESIGN.md` §16: el paquete instala
`include/strata/core/*` con las **mismas rutas y nombres** que el motor consumidor, pero
con layouts divergentes (p. ej. `row_base`). Mezclar ambas copias en una unidad de
traducción compila y enlaza limpio y **corrompe en silencio**. El aislamiento del
ejercicio (`-Dstrata=kvjpkg_strata -fvisibility=hidden`) es una muleta, no una solución.

## 1. Superficie medida (sondas de esta sesión)

- **Lo que el consumidor ve hoy**: `include/kv_journal/kv_journal.hpp` es `namespace
  kv_journal` con pimpl (`struct Impl;`, línea 158) y **no incluye ninguna cabecera
  `strata/*`** → la API pública ya está limpia. Todo el problema es interno.
- **Cabeceras vendidas en el espacio del motor**: 15 ficheros
  (`include/strata/core/*` 12 + `geometries/flash_next.hpp`, `kernels/qsa.hpp`,
  `artifact/model_family.hpp`), ~4.662 líneas contando `src/conversation_file.cpp`
  (la implementación heredada de F0).
- **Símbolos realmente referenciados** desde `src/` + `tests` (22), con su reparto:

| Símbolo | adaptador (`src/kv_journal.cpp`) | tests heredios/propios |
|---|---|---|
| `ConversationDiskCache` | sí | 7 ficheros |
| `ConversationKv` | sí | 7 |
| `SavedConversation` | sí | 7 |
| `SessionFileIdentity` | sí | 5 |
| `ConversationCheckpoint` | sí | 3 |
| `ConversationBuffer` | sí | 2 |
| `ConversationImageKey` | sí | 0 |
| `SessionError` / `SessionStatus` | sí | 1 |
| `ConversationCache` | no | 3 |
| `ConversationDiskAsync` | no | 2 |
| `SessionWriteOptions` | no | 4 |
| `SessionReadLimits`, `SessionSaveLive` | no | 2 |
| `SessionConfig`, `SessionHasher`, `SessionIdentityBuilder`, `SessionInputs`, `SessionKvSource`, `SessionModelFile`, `SavedConversation`*, `Codec` | no | 1 |
| `Progress` | no | 0 (solo se complica en cabeceras) |

Lectura útil: la superficie que **necesita** el adaptador son 9 símbolos; el resto está
arrastrado por los tests heredados de F0 o por include transitivo. Eso permite B1 en
dos tramos (núcleo usado por el adaptador primero, tests después) sin cambiar
comportamiento.

## 2. Decisiones de diseño (B0)

1. **Namespace propio anidado en el nuestro**: `kv_journal::core`, `kv_journal::kernels`
   y `kv_journal::artifact` (los tres subnamespaces originales cuelgan de
   `kv_journal`, no de un `internal` intermedio: menos diff y el mismo aislamiento).
   Un consumidor que ya usa `kv_journal::` no puede arrastrar nuestros tipos por
   descuido, y desaparece toda colisión con `strata::core`.
2. **Rutas privadas: `src/internal/`** (mis nombres de fichero) y **no se instalan**:
   sugerencia del revisor externo (27-12) aceptada — el header público es pimpl y no
   incluye ninguna cabecera interna, así que el paquete no exporta detalles de
   implementación. El paquete pasa a instalar **un solo header**,
   `include/kv_journal/kv_journal.hpp`; los tests y herramientas del repo acceden a
   `src/internal/` por include directory de build (y por `FILE_SET` en CMake ≥3.23).
   Criterio duro: `grep -rn 'include/strata\|strata::core' include src` → 0
   coincidencias, y `find <prefijo>/include -type f` → 1 fichero.
   *Nota B0→implementación*: B0 preveía `include/kv_journal/internal/` (instalado);
   el revisor mostró que no hace falta instalarlo y esa es la decisión final.
3. **El formato en disco NO cambia**: las estructuras se serializan a mano
   (`put_payload`, enteros little-endian), así que renombrar tipos no altera un byte.
   Queda fijado por `docs/STRSESS-FORMAT.md` y lo verifica el lector independiente
   `tools/strsess_header_check.py`. Las 9,0 GB de entradas reales del ejercicio
   (`~/kv-journal-strata-integration/ab/journal`) deben seguir leyéndose sin
   conversión: son el caso de prueba, no se borran.
4. **Procedencia y licencia**: el código renombrado sigue siendo MIT de Strata
   (`LICENSES/Strata-MIT.txt`); `NOTICE.md` y `docs/PROVENANCE.md` pasan a decir que
   es una **copia propia mantenida por este proyecto** (fork interno con nombre
   propio), con el ancla de origen (`Strata-upstream` `local/kvjournal-0236`,
   `a3f930bf8`, base `v0.2.36`). Con B, `docs/PROVENANCE.md` gana valor: se puede
   re-auditar el diff contra el ancla sin ambigüedad de nombres.
5. **Ventaja añadida**: al ser copia nuestra, podemos **corregir lo que hoy nos
   muerde** sin pelear con upstream (p. ej. exponer `stages()`/`chain` para v1 —ya
   resuelto por fuera con `read_chain`— y las fronteras de checkpoint finas del
   pendiente P1). B no es solo cosmético: es lo que habilita P1.

## 3. Mecánica prevista de B1 (para ejecutar con ventana limpia en los benches)

> Como se ejecutó realmente (27-12): el destino fue `src/internal/` en vez de
> `include/kv_journal/internal`, el namespace `kv_journal::{core,kernels,artifact}` en vez
> de `kv_journal::internal`, y los headers **no se instalan** (sugerencia del revisor). Lo
> registrado y verificado está en §6; la comparación byte a byte del punto 6 sigue valiendo
> porque el contenido no cambió, solo la ruta.

- `git mv include/strata include/kv_journal/internal` + renombrar `namespace
  strata { namespace core {` → `namespace kv_journal { namespace internal {` en los 15
  ficheros; mismos cambios en `src/conversation_file.cpp` y en el `using namespace` del
  adaptador (`src/kv_journal.cpp:16`).
- `CMakeLists.txt`: `install(DIRECTORY include/...)` deja de publicar `strata/`;
  `kv_journalConfig` exporta solo `kv_journal/`. Los includes internos pasan a
  `"kv_journal/internal/..."`.
- Tests: renombrar tipos en los 9 ficheros de test que los citan (sin cambiar la
  lógica). Los tests heredados de F0 siguen siendo la red de seguridad del renombre.
- Orden: (a) núcleo + adaptador, `ctest` verde; (b) tests y limpieza de includes
  transitivos; (c) `cmake --install` y prueba con un consumidor que **no defina** el
  aislamiento `-Dstrata=...`.

## 4. Criterios de aceptación (B1–B3)

(Los cuatro criterios están verificados 27-12; el registro con sondas está en §6.)

1. `grep -rn 'strata::core\|include/strata' include src tools examples` → 0.
2. `ctest` completo verde (hoy 17/17) sin cambiar aserciones.
3. Compatibilidad de formato: test que escribe con el paquete publicado (`v0.1.3` o
   `v0.2.0` según exista) y lee con la rama B, y al revés; `strsess_header_check.py`
   OK sobre ambos; `read_chain`/`merged_chain` devuelven los mismos bytes sobre una
   entrada real del journal del ejercicio.
4. Prueba de valor: el brazo del ancla se compila y pasa **sin**
   `-Dstrata=kvjpkg_strata -fvisibility=hidden` (`kvj_wire_test` WIRE-OK y el ciclo
   pass1/pass2 otra vez en verde). Si esto pasa, la colisión está muerta.

## 5. Riesgos y mitigationes

- **Deriva frente a upstream**: al renombrar, ya no podemos re-sincronizar cabeceras de
  Strata con un cherry-pick limpio. Mitigación: congelar el ancla (`v0.2.36`) en
  `docs/PROVENANCE.md` y registrar cada desviación con su motivo (la disciplina que ya
  usa `NOTICE.md`).
- **Renombre con `sed` ciego** que toque cadenas o comentarios: el renombre es
  por fichero y se audita con `git diff --stat` + revisión de los puntos donde
  `strata::core` aparece en cadenas de error o en texto de docs.
- **Tamaño del cambio** (~4.700 líneas tocadas): se ejecuta en commits separados
  (cabeceras → implementación → tests → empaquetado) y `ctest` en cada paso.

## 6. Estado de ejecución (27-12)

- **B1 paso 1 — renombre (hecho, `47d9798`)**: `git mv` + renombrado de los 15
  ficheros y del `using namespace` del adaptador. `grep -rn 'strata::core\|include
  "strata/\|namespace strata' include src` → **0 coincidencias**; `ctest` **17/17** sin
  tocar aserciones.
- **B1 paso 2 — headers privados (hecho)**: los internos viven en `src/internal/` y
  **no se instalan**. Sonda de aceptación: `cmake --install` → el prefijo contiene un
  único header (`find <pfx>/include -type f` → `include/kv_journal/kv_journal.hpp`) y
  el consumidor externo, enlazando solo contra ese prefijo, imprime
  `EXTERNAL-OK tokens=16 chain=3+3 stages=2 restored bytes verified`.
- **B2 — matriz de lectura cruzada (hecha, scratch en `/tmp/opencode/kvj-xver/`)**:
  fixture común (base `store()` de 16 filas + un `append()` de 8, dos stages,
  `identity` fijo) escrito y leído con `v0.1.3` (worktree del tag) y con la rama B.
  Los **cuatro** cruces (v013→B, B→v013, v013→v013, B→B) dan `XVER-READ-OK` y el
  **mismo hash FNV-1a de todos los ficheros en disco**:
  `XVER-WROTE … total=cf75faddb2292c28` en ambos escritores → el renombre no cambia
  un byte. Además: `strsess_header_check.py` OK sobre las **8 entradas v1 reales**
  del journal del ejercicio (`ab/journal/namespaces/kv-wiring/persistent/*`, payloads
  de 1,19 a 2,74 GB; el journal medía 9 GB al documentarlo y ahora 16 GB tras la
  sesión del brazo) — lectura completa de esas entradas por la API llegará con B3,
  que exige re-enlazar el motor.
- Efecto secundario útil del test: la doc de `best()` exigía consulta estrictamente
  más larga que el prefijo (`docs/API.md:94`); mi primera versión del test la violó y
  `best()` no devolvió nada aunque `find()` sí. Lo confirmé por sonda y añadí la nota
  en `docs/API.md` (la doc ya lo decía; el error fue del test).
- **B3 — brazo real sin aislamiento (HECHO 27-12, ventana limpia 14:28)**: el mismo
  ancla `v0.2.36` cableada compilada contra la rama renombrada **sin**
  `-Dstrata=kvjpkg_strata` ni `-fvisibility=hidden` (knob nuevo en el ejercicio:
  `STRATA_KVJ_NO_ISOLATION=ON`; build `strata/engine/build/hip-noiso`, config
  `ab/strata-kvj-ab-noiso.json`, log `ab/engine-noiso.log`). Sonda previa: 0
  coincidencias de las dos flags en `build.ninja`. Resultado: build HIP `rc=0`;
  `kvj_wire_test` sin aislar `WIRE-OK`/`LOAD-OK` (con `v0.1.3` sin aislar: segfault);
  `pass1` restauró 79811 tokens **escritos por la librería anterior**
  (`restored … in 0.0 ms`, `(checkpoint) in 74.0 ms`, `79818 = 79811 reused + 7 read
  in 2575 ms`); tras reinicio `pass2` `restored 79818 tokens … in 0.0 ms` → `(live)
  in 71.4 ms` → `79839 = 79818 reused + 21 read in 2152 ms`; 237 líneas de log sin
  ninguna firma de fallo. El `park` de `pass1` no reescribió ficheros porque
  `contains()` ya tenía esa conversación (`conversation_disk.hpp:212`, `:162`) — por
  eso la escritura de la rama B a escala de modelo la cubre la matriz de hashes
  idénticos de arriba, no este `park`. Evidencia y detalle en
  `~/kv-journal-strata-integration/RESULT.md` (§«Objetivo B / B3») y
  `WIRING-DESIGN.md` §17. **La colisión está muerta para un consumidor real.**
