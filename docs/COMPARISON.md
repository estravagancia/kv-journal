# Comparación honesta con LMCache, vLLM y SGLang

Foto: 26-12-2026, basada en la documentación pública de cada proyecto (URLs
abajo). No se ha ejecutado ninguno de esos sistemas en esta máquina ni se han
medido frente a `kv-journal`.

## Qué es cada cosa (según su documentación)

- **vLLM — Automatic Prefix Caching (APC)**: caché de prefijos dentro del motor.
  Reutiliza «the longest run of full blocks at the start of the prompt that is
  already cached»; el hash de cada bloque cubre todos los tokens anteriores, y
  solo reduce el tiempo de prefill, no el de decode. En vLLM hay además
  offloading nativo de CPU/almacenamiento vía `OffloadingConnector` y backends
  externos como LMCache o FlexKV.
  Fuente: https://docs.vllm.ai/en/latest/features/automatic_prefix_caching.html
  y https://docs.nvidia.com/dynamo/knowledge-base/modular-components/backends/kv-cache-offloading
- **SGLang HiCache**: jerarquía de tres niveles: L1 GPU (HBM), L2 memoria host
  (privada de cada instancia) y L3 almacenamiento externo (`file`, `fast_file`,
  Mooncake, 3FS, NIXL, AIBrix…). Extiende RadixAttention para reutilizar
  prefijos compartidos, con prefetch desde L3 y políticas de escritura
  (`write_through`, `write_through_selective`, `write_back`).
  Fuente: https://docs.sglang.io/docs/advanced_features/hicache_design
- **LMCache**: capa de gestión de caché KV independiente del motor (daemon/modo
  MP), con almacenamiento en niveles: RAM, disco local, Redis/Valkey, Mooncake,
  S3, NIXL, GDS, etc.; reutilización más allá de prefijos con CacheBlend, y
  transferencia para PD-disaggregation. Integra con vLLM y SGLang.
  Fuente: https://docs.lmcache.ai/ (portada) y
  `github.com/LMCache/LMCache`.

## Qué es `kv-journal`

Biblioteca C++20 standalone extraída de Strata (no es un servidor ni un motor):

- Caché KV persistente en disco formada por **una imagen base por stage + una
  cadena de segmentos delta** (rango de filas por segmento), con índice
  versionado y checksum.
- `append` añade deltas hasta un tope de **32 segmentos por stage (base + 31
  deltas)** y una guarda de **mitad de los bytes de la base**; al superarla, el
  consumidor compacta con un `store` completo extendido.
- Publicación atómica por renombres, validación de identidad/tamaño/payload al
  reabrir, namespaces por consumidor, «no usar ≠ eliminar» para entradas de otra
  compatibilidad, y recuperación tras caída de una transferencia asíncrona
  completa staged (manifiesto durable).
- API pública mínima (`write_snapshot`, `read_snapshot`, `merge_segments`,
  `DiskCache`), tests en CPU y empaquetado CMake.

## Diferencias que importan (sin adornos)

| Aspecto | kv-journal | LMCache / vLLM APC / SGLang HiCache |
|---------|-----------|-------------------------------------|
| Forma | Biblioteca C++20, sin motor ni servidor | Sistemas completos integrados en motores Python/C++ (o daemon con API) |
| Integración GPU / transferencia | Ninguna: opera sobre ficheros y buffers; sin kernels ni DMA | Copia GPU↔host↔disco con kernels, overlap y prefetch (p. ej. HiCache) |
| Alcance de reutilización | Prefijo exacto de una conversación cacheada, con deltas por stage | Prefijos, árboles radix, entre instancias/nodos y a veces reutilización no-prefijo (CacheBlend en LMCache) |
| Niveles | Disco local (ficheros); lo que haya en RAM lo decide el llamador | GPU + host + disco/red con políticas de eviction, prefetch y write-back |
| Compresión / cuantización | Ninguna | LMCache tiene serde/CacheGen/compresión; HiCache tiene layouts y backends de almacenamiento |
| Recuperación tras caída | Transferencias staged completas se recuperan al reabrir; un stage cortado a medias se descarta | Offload asíncrono y persistente; cada proyecto documenta su propia durabilidad |
| Benchmarks publicados | Solo coste de restauración de la biblioteca (mediana 32 ficheros 1,606 ms vs imagen entera 1,278 ms en datos sembrados) | Benchmarks de TTFT/throughput con GPUs y modelos reales publicados por sus proyectos (p. ej. paper de LMCache, blog de HiCache) |
| Madurez / adopción | Tags publicados `v0.1.*` (primero, 26-12-2026; lista en la página de tags), un solo equipo | Proyectos con adopción en producción y múltiples integraciones |

## Qué aporta y qué no

**Puede aportar** (hipótesis a comprobar con mediciones que aún no existen):
- Un motor C++ pequeño que quiera caché KV persistente en disco con formato
  propio, sin llevar un stack Python/daemon ni GPUs en la capa de almacenamiento.
- Journalización por deltas: añadir tramos nuevos a bajo coste en vez de
  reescribir la imagen entera, con compactación acotada (guarda de 32 segmentos
  o mitad de base). En la biblioteca, la cadena completa de 32 ficheros cuesta
  +0,33 ms sobre una imagen entera en el escenario medido.

**No aporta / no sustituye**:
- No es un sistema de offloading de GPU para vLLM/SGLang: no transfiere
  tensores a/desde GPU, no tiene kernels, ni prefetch/overlap, ni árbol radix
  multi-request.
- No tiene eviction multi-nivel, ni almacenamiento distribuido/red, ni
  compresión, ni reutilización no-prefijo.
- No hay números de TTFT/throughput ni comparación medida contra esos sistemas;
  afirmar superioridad sería infundado.
- Su formato está acoplado a la geometría/checkpoints de Strata (stage, `row_base`
  por capa, `live`/`checkpoints`); no es un formato estándar entre motores.

## Referencias consultadas (26-12-2026)

- vLLM APC: https://docs.vllm.ai/en/latest/features/automatic_prefix_caching.html
- SGLang HiCache: https://docs.sglang.io/docs/advanced_features/hicache_design
- LMCache: https://docs.lmcache.ai/ y https://github.com/LMCache/LMCache
- Offloading por motor (Dynamo): https://docs.nvidia.com/dynamo/knowledge-base/modular-components/backends/kv-cache-offloading
