# Verificación externa (reproducible) — English below

El único pendiente del proyecto: que alguien ajeno al entorno de desarrollo confirme que
el paquete publicado funciona como dependencia independiente. Está guionizado:

```sh
bash tools/external-check.sh [ref]   # ref: tag, rama o commit; por defecto, el último tag
```

El script, desde un **clon limpio del repo público**:

1. anota OS, compilador, CMake y git, y el **SHA exacto probado**;
2. configura, compila y pasa `ctest`;
3. instala en un prefijo de un solo uso;
4. compila y ejecuta un consumidor externo (`tools/external-consumer/`) que solo usa los
   encabezados públicos y `find_package(kv_journal CONFIG REQUIRED)`: `store` →
   `append` → `close` → reopen → descubrimiento → lectura y `merge` de la cadena →
   verificación de los bytes recuperados.

Todo queda en `<tmp>/kv-external-check/external-check.log`. Si lo ejecutas en una máquina
ajena al proyecto, comparte ese log: es la validación que falta. Nota: la herramienta
existe a partir del commit que la añadió; pruébala con una ref que la incluya (`main`, o
un tag posterior).

## English

The project's one open item: someone outside the development environment confirming that
the published package works as an independent dependency. It is scripted:
`bash tools/external-check.sh [ref]`. From a **clean clone of the public repo**: records
OS/compiler/CMake/git and the **exact SHA tested**; configures, builds and runs `ctest`;
installs into a throwaway prefix; then builds and runs an external consumer
(`tools/external-consumer/`) that uses only the public headers and
`find_package(kv_journal CONFIG REQUIRED)`: store → append → close → reopen → discover →
read and merge the chain → verify the restored bytes. Everything is teed to
`<tmp>/kv-external-check/external-check.log`; if you run it on your own machine, please
share that log — it is the missing external validation. The tool exists only at refs that
include it (`main`, or a tag after it was added).
