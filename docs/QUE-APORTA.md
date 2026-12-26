# Qué aporta kv-journal, explicado sin tecnicismos

> English version: [QUE-APORTA.en.md](QUE-APORTA.en.md). El original en
> español es el texto autoritativo; la traducción lo sigue sección por sección.

## En una frase

Es una **libreta de memoria para conversaciones de una inteligencia
artificial**: guarda en disco lo que ya se calculó, de forma que al volver a una
conversación se pueda recuperar en lugar de empezar de cero.

## Cómo leer este proyecto según lo que busques

Tres niveles, de menos a más técnico. Cada uno tiene su sección:

1. **Si usas (o quieres usar) una IA en tu propia máquina** y solo quieres saber qué
   cambia en el uso diario: lo de abajo, «Qué problemas resuelve» y «Qué NO es». La idea
   que importa ahí no es este código: es que un modelo local pueda **recordar entre
   sesiones** sin volver a calcular todo, y qué hay que tener encendido para que eso
   ocurra. Un detalle que casi nadie sabe: lo que calculó un modelo no lo puede
   reutilizar otro modelo distinto, y cambiar de versión o de ajustes deja ese recuerdo
   inservible **a propósito** (se deja en el disco, no se borra).
2. **Si te interesa la pieza concreta** (cómo se guarda y se recupera sin reescribir
   gigabytes cada vez): «La idea, con una comparación cotidiana» y «Qué problemas
   resuelve», con los números que sí tenemos medidos en «Measured limits» del README.
3. **Si quieres copiar el modo de trabajar en tu proyecto**: cada afirmación de este
   repo va con su pregunta, el programa que la produjo y el número que la cierra
   (`docs/measurements/` y `tools/run-bench.sh`). Lo que viaja a tu máquina son las
   decisiones y la forma de medir; los valores, no: son de una sola caja.

## La idea, con una comparación cotidiana

Imagina que llevar la cuenta de una conversación larga es rellenar un cuaderno.

- Lo fácil sería **fotocopiar el cuaderno entero cada vez** que se añade una
  frase. Funciona, pero gasta mucho tiempo y papel.
- Lo que hace este proyecto es guardar **una foto completa al principio** y
  después ir **pegando hojas de cambios** solo con lo nuevo. Cuando se pide el
  cuaderno, se junta la foto con las hojas en orden.
- Para que no crezca sin control hay reglas: como mucho 31 hojas de cambios
  sobre la foto (32 partes en total) y, si los cambios ocupan más de la mitad de
  la foto, se hace una foto nueva y se tira lo viejo. Así el coste de recomponer
  queda acotado.

## Qué problemas resuelve

1. **No repetir trabajo.** Si el motor ya pensó una conversación, su “memoria
   interna” (lo que técnicamente se llama caché KV) se guarda en disco y se
   reutiliza tras reiniciar.
2. **Crecer poco a poco.** En vez de reescribir todo cada turno, solo se añade
   lo nuevo, con un límite claro. En la prueba de esta biblioteca, recomponer
   32 trozos costó 1,606 ms frente a 1,278 ms de leer una imagen entera: el
   sobrecoste es de unos 0,33 milisegundos (≈11 microsegundos por hoja
   extra), y por eso hay tope.
3. **No romper lo de otros.** Si dos versiones distintas del programa comparten
   la misma carpeta, cada una ignora las notas de la otra **sin borrarlas**.
   Antes se borraban; ahora se conservan para cuando vuelva la versión que las
   escribió.
4. **Sobrevivir a un cierre inesperado.** Si el programa muere mientras estaba
   guardando, al arrancar de nuevo se comprueba lo que quedó a medias: si la
   copia está completa se termina de publicar; si no, se descarta y se avisa,
   sin estropear lo que ya estaba bien guardado. Y antes que mezclar mitad
   nuevo y mitad viejo, prefiere descartar la entrada entera y volver a
   calcularla: nunca una memoria a medias. Estos comportamientos no son solo
   promesa: hay pruebas que obligan a fallar en cada momento clave del guardado
   (al escribir el índice, al publicarlo y al sincronizar la carpeta).
5. **Saber cuándo no fiarse.** Cada pieza lleva comprobaciones de integridad y
   de identidad (mismo modelo, misma configuración, mismos datos). Si algo no
   cuadra, no se usa.

## Qué NO es (para no prometer de más)

- **No es un motor de inteligencia artificial ni un acelerador de tarjeta
  gráfica.** Es una biblioteca de almacenamiento en disco; la parte que mueve
  datos dentro de la GPU no está aquí.
- **No compite cara a cara con LMCache, vLLM o SGLang.** Esos son sistemas
  completos con años de desarrollo, integrados en motores y con mediciones de
  velocidad reales. Este proyecto es una pieza pequeña y enfocada, pensada para
  un motor concreto (Strata), y no se ha medido contra ellos.
- **No se ha demostrado que acelere el motor en uso real en esta versión
  independiente.** El único número medido es el tiempo de recomponer los
  ficheros en esta biblioteca, en un equipo concreto. No hay medición de
  velocidad de respuesta con modelo y GPU.
- **No es un formato estándar entre motores.** Está ligado a cómo Strata
  organiza su memoria.

## Para quién es, y para quién no

- Para desarrolladores que quieran entender o reimplementar un mecanismo de
  journal KV en disco con garantías de recuperación e integridad, y que valoren
  un diseño con límites duros y pruebas de fallos.
- Para quien ya usa o mantiene un motor en C++ y quiere una caché en disco
  pequeña, sin arrastrar un sistema entero en Python.
- Para quien quiera estudiar o reutilizar la idea de “foto + hojas de cambios
  con tope y compactación”, aunque no use Strata.
- **Y para quién no:** quien busque una dependencia lista para integrar en
  producción con números de rendimiento reproducibles en su hardware. Este repo
  no los ofrece y lo dice: la única medida publicada es de esta biblioteca en
  una máquina (README «Measured limits», método en `docs/BENCHMARK.md`), y la
  validación externa independiente sigue pendiente (`docs/EXTERNAL-TEST.md`).

## En qué parte es trabajo nuestro

El Journal KV (la idea de la foto más hojas de cambios, su implementación y sus
pruebas) es trabajo propio del autor de estas notas, según `CREDITOS.md`. La
capa base de caché en disco de la que parte es del fork de kinoyu-ai (CacheKV),
construida sobre Strata, cuyo motor es de Niko1221 y colaboradores (licencia
MIT). La API pública independiente, los tests nuevos, las herramientas y esta
documentación son de este proyecto. Detalle auditable en `docs/PROVENANCE.md` y
`NOTICE.md`.
