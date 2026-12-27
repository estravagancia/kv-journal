# Guía de diseño — la versión de producción de Strata (nov-2026)

Guía para quien integre kv-journal en el Strata **original** (el foco de este
workspace): qué hace la versión personalizada de producción, qué cuesta y qué
conviene dimensionar. Fuentes: la memoria de `~/Strata` (`decisiones.md` ADR-036
y ADR-038, `contexto-index.md` `[deploy:kvdisk]`, `notas-forks-upstream.md`) y
las medidas de este repo. Las cifras de producción son de la versión
personalizada, no del Strata original.

## El régimen de kv-disk en producción

- **Techo autolimitado**: `--conversation-cache-disk-mib` default 12.288 MiB con
  autoexpulsión LRU y `--conversation-cache-disk-min-free-mib` default 512.
  Medido en régimen (13-11): uso clavado 12,0–12,6 GB (93–97 %), `entries=15`,
  desalojos `(LRU capacity)` rutinarios sin FATAL; `(superseded)` no es desalojo.
  La política de limpieza es la del propio motor (ADR-036/T23); limpieza manual
  solo puntual con el engine parado.
- **Espejo en cada límite de respuesta**: con `--conversation-cache-persist`, el
  disco espeja **todas** las conversaciones aptas para RAM, sea cual sea el
  tamaño (falsado 14-11 el «solo espeja ≥60.001 tok»: el umbral solo gobierna el
  desbordamiento; qué lo gobierna exactamente no está comprobado localmente).
- **Valor medido**: `restored 77944 tokens` en 286,9 ms (13-11, 3er reinicio) y
  `restored 74118 tokens en 289,5 ms` (era 0.1.57.91); prefill post-reinicio
  −92,7 % (633,6 ms vs 8 651,7 ms en la pareja K1, ADR-036).
- **Coste aceptado (ADR-038, decisión del usuario)**: ~0,12 s por copia
  (79 espejos de 120–140 ms en la ejecución); chat ~1–2 %, agente ~2–4 %,
  prompts largos incierto. El gate de neutralidad falló; se mantiene conociendo
  el coste. El coste no está en el prefill (hit de expertos y `prompt_tps`
  idénticos en ambos brazos).

## Divergencia frente al Strata original

- El Strata original **no tiene** `conversation_disk*`: no existe en `v0.7.8`
  ni en la base 0.2.36 (`git grep 'journal-kv'` vacío; ver `docs/PROVENANCE.md`).
- La capa de disco de producción es el fork **CacheKV de kinoyu-ai** (6 commits
  sobre v0.2.12): `--conversation-cache-dir`, `-disk-mib` 12288,
  `-disk-min-tokens` 60001, `-disk-min-free-mib` 512, `-tier-order`,
  `-persist`. El journal KV (cadena de segmentos, índice `STKVIX2`, guardas) es
  trabajo de estravagancia sobre esa base, y el porte asíncrono «esperar en vez
  de saltar» es de kinoyu + ajuste local.
- Consecuencia para la integración: kv-journal no es un parche sobre el Strata
  original; es una biblioteca que el motor adopta. La identidad por contenido
  (modelo+pesos, tokenizador, cuantización/geometría KV, formato del estado)
  queda fuera de la biblioteca y la pone el consumidor (ver `docs/API.md`).

## Dimensionado para la biblioteca

- **Tasa de bytes por token**: 26–34 KB/token en producción (medido en el
  ejercicio; `docs/INTEGRATION-EXERCISE.md`). Usar ese rango para fijar
  presupuestos (`Options::budget`) y el `estimate` de `store`/`append`: un
  `estimate` inflado no es inocuo — el `append` comprueba la guarda de la
  mitad de la base con ese valor: la guarda está en `extensible()`
  (`src/internal/core/conversation_disk.hpp:309`), la sonda de elegibilidad que `append`
  llama antes de aceptar la captura.
- **Mezclar versiones sobre el mismo directorio**: una entrada que declare prefijos
  compartidos (`shared_prefixes`) se escribe con índice `STKVIX3`/`STKVIX4`. Un motor con
  la librería `v0.1.*` la descarta y **la borra** (`discard … different model/build/
  configuration`); con `v0.2.*` en adelante se conserva en `quarantine-*` sin usarse.
  Sondeado 27-12 compilando el mismo programa contra cada versión (docs/PREFIX-REUSE.md
  §4ter). Regla práctica: no compartir un directorio de journal entre `v0.1.*` y
  `v0.3.0`+; si hace falta, usa namespaces separados (`Options::name_space`).
- **Journal**: los deltas solo acumulan hasta la mitad de la base; una base
  pequeña con un delta grande compacta (reescribe) en vez de journalizar. En
  producción el motor lo resuelve con la política de disco; en la biblioteca es
  la guarda `journal_max_segments` (32) + mitad de la base.
- **Persistencia**: `Options::persistent` hace que el índice y las entradas
  sobrevivan al reinicio; sin ella, el caché es de sesión. El `best()` de
  producción debe pasar el mismo `cvec` con que se guardó la entrada
  (`docs/API.md` — contrato fijado con `kv_journal_contracts_test`).
- **LRU**: la biblioteca evicta por presupuesto; una conversación activa
  desalojada por LRU paga el prefill completo, sin error (observado en
  producción, no en la biblioteca).
