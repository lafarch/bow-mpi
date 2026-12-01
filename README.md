# Bolsa de Palabras con MPI

Proyecto Clausura de *Cómputo Paralelo y en la Nube* (ITAM). Cuenta las palabras de
`k` libros descargados de Project Gutenberg y escribe la matriz de bolsa de palabras
(filas = libros, columnas = vocabulario) en un CSV. Hay una versión serial y una paralela
con MPI; el programa imprime el speed-up.

## Requisitos (WSL Ubuntu)

```bash
sudo apt update
sudo apt install -y build-essential openmpi-bin libopenmpi-dev libcurl4-openssl-dev git
```

## Uso

```bash
make
scripts/run.sh <q>                         # q procesos, libros de data/urls.txt -> results/bow.csv
scripts/run.sh 4 data/urls.txt results/bow.csv 3 lpt
scripts/benchmark.sh                       # speed-up para q = 2, 4, 8 y ambos repartos
```

Equivale a `mpirun -np <q> ./bow <urls.txt> [salida.csv] [repeticiones=3] [reparto=lpt|cyclic]`.

- **Entrada:** número de procesos `q` y un archivo con una URL de texto plano por línea
  (`data/urls.txt`). También acepta rutas locales (líneas sin `://`) para pruebas sin red.
- **Salida:** `results/bow.csv`, primera columna `libro1..libroK`, resto = palabras en orden alfabético.
- **Reparto:** `lpt` (por tamaño de libro, por defecto) o `cyclic` (libro `i` al proceso `i mod q`).
- **Repeticiones:** serial y paralelo se repiten y se reporta la **mediana**, porque el tiempo
  de descarga varía mucho entre corridas.

## Estructura

```
src/bow.cpp           programa (serial + MPI)
scripts/run.sh        compila y ejecuta con q procesos
scripts/benchmark.sh  experimento de speed-up -> results/benchmark.txt
data/urls.txt         lista de libros
results/              CSV y resultados de los experimentos
docs/explicacion.md   explicación formal del método, corrección y speed-up
```

## Qué mide el speed-up

`speed-up = mediana(t_serial) / mediana(t_paralelo)`. Ambas versiones descargan los libros
(la descarga forma parte del problema) y el tiempo paralelo incluye pedir los tamaños, repartir,
descargar, contar y reunir la matriz en rank 0. Casi todo el tiempo es descarga, por lo que el
speed-up depende de la red y del balance de carga; ver `docs/explicacion.md`.

## Verificación

El programa compara en cada repetición la matriz serial con la paralela e imprime `IGUALES`.
Además, se probó con MPICH, una red simulada y libros sintéticos de tamaños muy distintos
(1 a 8 procesos, k = 1 y k = 6): el CSV coincide con un conteo independiente en Python.
La corrida con libcurl, OpenMPI y la red real queda para quien ejecute el proyecto.

## Limitaciones

- Tokenización ASCII: palabras de 2 o más letras/dígitos, en minúsculas; los acentos separan palabras.
- Se descartan encabezado y licencia de Gutenberg (lo que queda fuera de `*** START OF` / `*** END OF`).
- Si una URL falla tres veces, el programa se detiene con un mensaje.
- Un libro muy grande domina el tiempo paralelo: ningún reparto puede bajar de lo que tarda el libro más grande.
