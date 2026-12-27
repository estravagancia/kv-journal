# REUSO DE PREFIJOS — nota de diseño (P1, sin empezar)

Documento de diseño local del repo (ES autoritativo). Fecha: 27-12-2026 (corregida la
misma tarde dos veces: primero contra el fuente propio, después contra el del motor).
Sustituye la redacción que figuraba como «match todo-o-nada» en
`docs/INTEGRATION-EXERCISE.md` (hallazgo 4b) y en `docs/API.md` hasta la mañana del 27-12:
esa descripción del mecanismo era incorrecta.

## 1. Qué hace el matcher (hecho, con fuente y sonda)

- `conversation_prefix()` (`src/internal/core/conversation_cache.hpp:434`) compara los ids
  de **un checkpoint** contra los primeros `n` tokens de la consulta y devuelve `n`, o 0 si
  no coinciden o `n >= ids.size()` (la consulta debe ser estrictamente más larga).
- `ConversationDiskCache::best()` (`src/internal/core/conversation_disk.hpp:125-141`)
  recorre `e.live` **y todos** `e.checkpoints` y se queda con la coincidencia más larga.
- O sea: el reuso **es parcial y cruza conversaciones distintas**. No hay «todo-o-nada».

Sonda (`/tmp/opencode/kvj-prefix-probe.cpp`, 27-12, API pública, enlazada contra `main`):

| Entrada guardada | Consulta | `best()` |
|---|---|---|
| 24 tokens, checkpoints en 8 y 16 (llegan en el `Snapshot`) | 1..24 + 1 más | `tokens=24 live=1` |
| idem | 1..16 + 3 distintos | **`tokens=16 live=0`** ← reuso entre conversaciones distintas |
| idem | 1..8 + 5 distintos | `tokens=0` |
| idem | 1..12 + 3 distintos | `tokens=0` |
| idem | exactamente 1..24 | `tokens=16 live=0` (el vivo exige consulta estrictamente más larga) |

Las filas de `tokens=0` no son un fallo del matcher: en disco **no quedó esa frontera**.

## 2. El motor ya elige una frontera compartida — y la marca (hecho, con fuente)

En el árbol limpio del ejercicio (`~/kv-journal-strata-integration/strata`, ancla
`v0.2.36`), `engine/src/program/generate.cpp`:

- `--prompt-cache` vale **6 por defecto** (`:1335`) y `--prompt-cache-root` **2048**
  (`:1381`, opción en `:4562`/`:4609`).
- Con eso, un prompt leído desde 0 se parte además en su **primer límite de turno** —el fin
  del system prompt con las tools— si alcanza `--prompt-cache-root`, y ese checkpoint
  «becomes the chain's root, which the retention policy pins (conv_cache.hpp), so the next
  new chat reads only what comes after it» (`:27925-27937`, PR #65 upstream).
- `pin=N` (clave de petición): «the first N prompt tokens are a shared read-only prefix
  (a long document that many short queries follow)… N queries cost one prefix, not N»
  (`:24168-24172`); requiere `--prompt-cache 3` o más.
- `STRATA_CACHE_MESSAGE_BOUNDARY` añade un checkpoint en el límite de mensaje
  (`:27938-27941`).
- En la retención de RAM el root y los `pinned` nunca son víctima
  (`engine/include/strata/program/conv_cache.hpp:37`, `:57-75`).

`pinned` es **marca de ejecución**: `conversation_cache.hpp:57-60` dice «it is not in the
session file, a request that pins the same prefix again sets it».

## 3. Dónde se pierde la frontera al bajar a disco (hecho, con fuente y sonda)

Hay **dos políticas de elección** en el mismo árbol, y solo una mira el pin:

| Ruta | Elige | Fuente |
|---|---|---|
| ficheros de sesión | el **más profundo `pinned`**, si lo hay; si no, el más profundo | `session_deepest_checkpoint` / `session_checkpoints_to_save`, `src/conversation_file.cpp:1247-1262` (comentario: «a pinned shared prefix (pin=N) is the resume point the next queries want») |
| **journal / caché en disco** | **solo el más profundo por tamaño**, ignorando `pinned` | `ConversationDiskCache::session_checkpoint`, `src/internal/core/conversation_disk.hpp:542-546`; lo usan `store()` (`:222-225`, `:233-235`) y `append()` |

Y la API pública no transporta el pin: `kv_journal::Checkpoint`
(`include/kv_journal/kv_journal.hpp:35-40`) no tiene ese campo y el adaptador del ejercicio
lo descarta por diseño (`~/kv-journal-strata-integration/adapter/kv_adapter.cpp:24-26`).

Sonda (`/tmp/opencode/kvj-pin-probe.cpp`, 27-12, a nivel interno con `pinned=true`):

```
cadena: root de 16 tokens PINNED + periódico de 38 (sin pin)
  persistado: 1 checkpoint(s)  len=38 pinned=0
  chat nuevo, comparte el root (16) -> best(): tokens=0     (misma sesión)
  tras reapertura, mismo chat      -> best(): tokens=0
```

Consecuencia: **el prefijo compartido que el motor retiene en RAM muere en la frontera con
disco.** Lo mismo se leyó en el árbol de producción de esta caja
(`~/Strata-upstream`, rama `local/up14-rebase-0236`): su `engine/include/strata/core/
conversation_disk.hpp` tiene el mismo `session_checkpoint` por tamaño, y su escritor asíncrono
pasa la cadena real del motor (`conversation_disk_async.hpp:54`). Así que en producción el
reuso del system prompt funciona mientras el proceso vive (por la raíz `pinned` en RAM) y se
pierde tras un reinicio. [I] Que sea el comportamiento esperado por upstream es una
inferencia; lo verificado aquí es el código y la sonda.

## 4. Diseños para arreglarlo

**P1-a — que la ruta de disco respete el pin** (el arreglo pequeño; ninguna cambio de formato):

- `session_checkpoint` (de `conversation_disk.hpp:542`) pasa a preferir el `pinned` más
  profundo cuando existe, igual que `session_deepest_checkpoint`. Esas ~6 líneas son la
  diferencia entre «el journal guarda el mid-conversation» y «guarda el prefijo compartido».
- La API pública necesita transportar la marca: un campo en `Checkpoint`
  (`bool shared = false`, aditivo → `v0.2.1`). Con eso el consumidor cableado puede decir
  cuál es su raíz compartida, y `store()` la elegirá.
- No hace falta persistir la marca: la **elección** de frontera ocurre al guardar, y el
  registro escrito es el mismo. Persistirla solo serviría para re-pinear en RAM tras
  restaurar (eso sí sería cambio de formato, y puede esperar).

**P1-b — hasta `k` fronteras como longitudes** (cubre el patrón agéntico de varios niveles):

- Para una conversación lineal, las fronteras son prefijos de `live.ids`, que el índice ya
  guarda a 4 B/token (`store()` reserva ese tamaño en `:215-228`). Persistir solo la
  **longitud** de cada frontera (un `int64`) cuesta `O(#fronteras)` —cientos de bytes— en
  vez de `O(#fronteras × longitud)` (con checkpoints completos: ~12 MB de índice para 150k
  tokens y 16 fronteras, que es lo que la política de «uno solo» estaba evitando).
- `best()` consideraría vivo, checkpoints explícitos y fronteras; la restauración se recorta
  con `merged_chain(..., to_rows=n)` (`include/kv_journal/kv_journal.hpp:176`,
  `src/kv_journal.cpp:449`, que por dentro recorta filas con `clip_image_rows`,
  `src/kv_journal.cpp:388`).
- Cambio de formato del índice: `STKVIX3` leyendo `STKVIX2`/`STKVIX1`
  (`src/internal/core/conversation_disk.hpp:538-539`); `STRSESS` de los payloads **no**
  cambia, así que los 16 GB del journal del ejercicio siguen legibles.
- Techo sugerido: `k ≤ 3` y separación mínima ≥1024 tokens, ambos en `Options`.

**Arte previo ya estudiado en esta caja** (no lo reinventamos):
`~/Strata-upstream/.opencode/memory/archive/2026-12-e.md` registro de
`ik_llama.cpp #3215` («lcp»): «Records `n_past_lcp` at the Longest Common Prefix divergence
boundary and forces a checkpoint right at that boundary»; `--ctx-checkpoints 2` fija **una**
raíz de prefijo estático, `3` añade un segundo nivel (contexto de proyecto/repo). Y
`archive/piezas/pieza4-kv-elastico.md`: «checkpoint en la unión de prefijo compartido…
anclado al límite natural LCP sin intervención del usuario». Eso es P1-b con `k=2..3`.

**Orden**: P1-a primero (pocos símbolos, sin formato, arregla el caso real medido), P1-b
después y con `k` pequeño.

## 4bis. P1-a aplicada (27-12, publicada en `v0.2.1`)

Hecho: `session_checkpoint` (`conversation_disk.hpp:542`) delega en
`session_deepest_checkpoint` (misma política que la ruta de ficheros de sesión) y
`kv_journal::Checkpoint` tiene el campo `shared`, que el adaptador traduce a `pinned`. Ningún
cambio de formato: la marca no se escribe; lo que queda en disco es la frontera que eligió.

Verificación (misma respuesta, build `/tmp/opencode/kvj-p1a-151121`): `ctest` **18/18** con
el test nuevo `kv_journal_prefix_test`, y `tools/pin_policy_probe.cpp`:

```
antes (v0.2.0):  persistado: 1 checkpoint(s)  len=38 pinned=0   → chat nuevo: tokens=0
ahora:           persistado: 1 checkpoint(s)  len=16 pinned=0   → chat nuevo: tokens=16
```

Lo que **no** cambia con P1-a: sigue habiendo **una sola** frontera por entrada (la
siguiente sección la convierte en varias).

## 4ter. P1-b aplicada (27-12, publicada en `v0.3.0`)

Varias fronteras por entrada, **como longitudes** (`Snapshot::shared_prefixes` +
`Options::{max_shared_prefixes,min_shared_spacing}`):

- El registro del índice son solo las longitudes (`int64` cada una, ascendentes). Es
  correcto porque una frontera es prefijo de `live.ids`, que el índice ya guarda: 8 bytes
  por frontera en vez de un checkpoint de `4 × longitud`. Medido con el test: una entrada de
  24 tokens con fronteras usa 1016 B de fichero frente a 992 B sin fronteras (+24 B).
- Magia explícita, como ya hace el par v1/v2: `STKVIX3` = fronteras sin cadena de journal,
  `STKVIX4` = fronteras + cadena. Sin fronteras, los bytes siguen siendo v1/v2.
- Límites al escribir (`normalise_shared`): la frontera más profunda siempre se queda; luego
  la siguiente al menos `min_shared_spacing` por debajo; máximo `max_shared_prefixes`
  (por defecto 16 y 1024 tokens; se avisa con `shared prefixes trimmed N -> M`).
- `append()` puede declarar fronteras nuevas para la conversación que extiende; si no
  declara, conserva las de la escritura completa.
- `best()` considera fronteras además de vivo y checkpoints; la restauración parcial es
  `merged_chain(..., to_rows = longitud)` (`include/kv_journal/kv_journal.hpp:176`).

Compatibilidad entre versiones (sonda con el programa `/tmp/opencode/kvj-boundary-compat.cpp`
compilado contra cada versión, 27-12):

| Quién escribió | Quién abre | Resultado (log real) |
|---|---|---|
| `main` con fronteras | `v0.1.3` | `discard 1: different model/build/configuration` y el directorio de la entrada **desaparece** (era el comportamiento previo a F2) |
| `main` con fronteras | `v0.2.1` | `quarantine 1: different model/build/configuration`, **los ficheros se conservan** en `quarantine-1-<pid>/` |
| `v0.1.3` (sin fronteras) | `main` | `indexed 1 entries, 992 bytes` y usable |

Consecuencia práctica: mezclar versiones sobre el mismo directorio exige `v0.2.*` o más
reciente; con `v0.1.*` una entrada con fronteras se pierde. Y el orden de las aperturas
importa al auditar: si un lector viejo ya la borró, el siguiente ve una raíz vacía (me pasó
en la primera ejecución de la sonda).

## 4quater. Cómo se activa en un consumidor (receta, y medido en el motor)

La marca no sale del aire: un consumidor la pide. En Strata (el brazo del ejercicio,
`~/kv-journal-strata-integration/`), la cadena completa es:

1. La petición HTTP lleva `"strata_prefix"`: `{"messages": K}` (las primeras K
   instrucciones), `{"message": I, "chars": N}` o `{"tokens": N}`. El serve la resuelve a
   `{"tokens": N}` con el LCP de los ids (`terminal/serve/server.py:6563`
   `resolve_prefix`).
2. El serve la pasa al motor como la clave `pin=N` (`terminal/serve/server.py:1712-1718`).
3. El motor marca ese checkpoint: `c.pinned = (c.ids.size() == L)` solo dentro de
   `pin_checkpoint`, que se invoca con `req_pin > 0`
   (`strata/engine/src/program/generate.cpp:27947-27955`). Sin `pin`, ningún checkpoint
   queda `pinned` y el journal no tiene frontera que conservar.
4. El adaptador copia `pinned` → `Checkpoint::shared` y, para varias fronteras,
   `Snapshot::shared_prefixes` (`~/kv-journal-strata-integration/adapter/kv_adapter.cpp`, P1-a/P1-b).

Medido con el brazo `latest` sobre `v0.3.0` (ventana limpia, dos conversaciones
distintas que comparten un system prompt de ~120k tokens): la conversación nueva arranca
en la frontera compartida — `restored 120024 tokens from the journal` (la longitud del
prefijo, no los 120067 tokens de la conversación aparcada) y el primer token baja de
34,6 s a 6,3 s. Sin `"strata_prefix"` la misma ejecución da `0 reused`. El registro
completo, con el cliente (`ab/run_p1.py`) y las dos ejecuciones descartadas por errores de
diseño del cliente, está en `~/kv-journal-strata-integration/RESULT.md`.

Dos trampas de la prueba, que valen para cualquier consumidor:
- El aparcado solo ocurre cuando **otra** conversación desaloja a la larga; un seguimiento
  en la misma conversación reutiliza desde la RAM del motor y no escribe nada.
- El journal no avisa cuando no hay coincidencia: `best()` devuelve `serial = 0` en
  silencio (`strata/engine/src/program/kvjournal_wiring.cpp:172` en el brazo); sin una línea `restored …` en el
  log del consumidor, la ejecución en frío y la ejecución sin coincidencia se ven igual.

## 5. Criterios de aceptación

1. Tests permanentes convirtiendo las sondas en `src/kv_journal_prefix_test.cpp`:
   (a) con una frontera `shared`/declarada, una conversación distinta que la comparte
   obtiene `tokens = longitud de la frontera`; (b) sin esa frontera, `tokens=0` (el caso de
   la sonda de arriba sigue siendo el comportamiento por defecto); (c) las fronteras de rama
   no-prefijo mantienen el mecanismo actual.
2. Compatibilidad: entradas escritas por `v0.2.0` se siguen leyendo y matcheando igual
   (mismo `tokens` en `best()`); para P1-b, decidir y documentar si `v0.2.0` ignora o
   rechaza una entrada con `STKVIX3`.
3. Coste de índice medido y registrado (longitudes: bytes por frontera, techo de `Options`
   aplicado).
4. `docs/API.md` y la nota del formato del índice actualizados; y en el ejercicio,
   `couplings.md` registra si el campo `shared` del adaptador basta o hay que tocar el motor.

## 6. Fuera de alcance

- Cambiar «la consulta debe ser estrictamente más larga que el punto de reuso»: es correcta
  para un motor (el último token siempre abre la ventana de verify,
  `conversation_cache.hpp:436-438`).
- Política de fronteras con imágenes intercaladas: la comparación de `imgs` ya existe en
  `conversation_prefix`, pero qué fronteras son válidas con imágenes es un caso aparte que
  el test debe cubrir antes de habilitarlo.
- La política de retención de RAM (`pinned` nunca es víctima): es del motor, no nuestra.
