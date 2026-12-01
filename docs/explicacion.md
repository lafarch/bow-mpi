# Bolsa de palabras con MPI: planteamiento, método y análisis

El orden es el de un problema estadístico: qué se quiere calcular, con qué notación,
qué propiedades tiene, cómo se calcula (serial y paralelo), por qué el resultado es correcto
y cuánto se gana.

## 1. Planteamiento

Se tienen $k$ libros en texto plano y se quiere la tabla que dice cuántas veces aparece cada
palabra en cada libro. Se pide una versión serial, una paralela con MPI para $q$ procesos y
comparar sus tiempos con el *speed-up*, que debe superar $1.2$.

## 2. Notación

**Definición 1 (palabras de un libro).** Para el libro $L_i$, $i=1,\dots,k$, sea
$\tau(L_i)=(w^{(i)}_1,\dots,w^{(i)}_{n_i})$ la sucesión de sus palabras: secuencias de al menos
dos caracteres alfanuméricos, en minúsculas, entre las marcas `*** START OF` y `*** END OF` de Gutenberg.

**Definición 2 (vocabulario).** $V=\bigcup_{i=1}^{k}\{w^{(i)}_j : j\le n_i\}$ con $m=|V|$,
ordenado alfabéticamente.

**Definición 3 (matriz de bolsa de palabras).** $M\in\mathbb{N}^{k\times m}$ con

$$
M_{iw}=\sum_{j=1}^{n_i}\mathbf{1}\!\left[w^{(i)}_j=w\right],\qquad i=1,\dots,k,\; w\in V .
$$

## 3. Propiedad que permite paralelizar

**Proposición 1 (la fila $i$ solo depende del libro $i$).** Por la Definición 3, $M_{i\cdot}$
es función únicamente de $\tau(L_i)$ y de $V$, y $V$ solo sirve para ordenar las columnas.

Consecuencia: las $k$ filas se calculan sin comunicarse entre sí. Lo único que se comparte
al final es el orden de las columnas.

## 4. Método

**Serial.** Para $i=1,\dots,k$: descargar $L_i$, contar $\tau(L_i)$ con un diccionario
(`unordered_map<string,int>`) y escribir la fila $i$ en `map<string, vector<int>>` (que ordena $V$).
Con $d_i$ el tiempo de descarga y $c_i$ el de conteo, y $t_i=d_i+c_i$:

$$
T_s=\sum_{i=1}^{k} t_i=\sum_{i=1}^{k} d_i+\sum_{i=1}^{k} c_i .
$$

**Paralelo.** Sea $B_0,\dots,B_{q-1}$ una partición de $\{1,\dots,k\}$ (el *reparto*).

1. El proceso $r$ descarga y cuenta los libros de $B_r$.
2. Serializa sus resultados como líneas `libro palabra cuenta` (solo conteos positivos).
3. Rank 0 los reúne con `MPI_Gatherv` y arma $M$.

**Proposición 2 (corrección).** La matriz paralela es igual a la serial.

*Demostración.* Como $\{B_r\}$ es partición, cada $i$ pertenece a exactamente un $B_r$, y ese
proceso calcula todos los $M_{iw}>0$ de la fila $i$. Entonces cada entrada positiva de $M$ llega a
rank 0 exactamente una vez, sin que dos procesos aporten a la misma entrada. Rank 0 inicializa $M$ en
ceros y escribe cada entrada recibida; no hay sumas que ordenar ni conflictos. Las entradas que
nadie envía son los ceros de la Definición 3. $\blacksquare$

El programa lo comprueba en cada corrida (`IGUALES`).

## 5. Tiempo y speed-up

Con las mismas $t_i$, el tiempo paralelo lo fija el proceso más cargado, más las partes que
no se reparten (pedir tamaños, $T_h$, y reunir y escribir, $T_f$):

$$
T_p \;=\; T_h \;+\; \max_{0\le r<q}\ \sum_{i\in B_r} t_i \;+\; T_f ,
\qquad
S=\frac{T_s}{T_p}.
$$

**Cota.** Las cargas $\ell_r=\sum_{i\in B_r}t_i$ suman $T_s$, luego el máximo es al menos el promedio;
y quien tenga el libro más grande carga al menos ese libro:

$$
\max_r \ell_r\ \ge\ \frac{1}{q}\sum_{r}\ell_r=\frac{T_s}{q},
\qquad
\max_r \ell_r\ \ge\ \max_i t_i .
$$

Por lo tanto, sin contar $T_h$ y $T_f$,

$$
S\ \le\ \min\!\left(q,\ \frac{T_s}{\max_i t_i}\right).
$$

**Caso homogéneo** ($t_i=t$ para todo $i$) con reparto cíclico, $|B_r|\in\{\lfloor k/q\rfloor,\lceil k/q\rceil\}$:

$$
S=\frac{k\,t}{\lceil k/q\rceil\, t}=\frac{k}{\lceil k/q\rceil}.
$$

Por ejemplo, $k=6,\ q=4$ da $S=6/2=3$; $k=8,\ q=4$ da $S=8/2=4$; $k=6,\ q=2$ da $S=6/3=2$.
Por eso conviene que $k$ sea múltiplo de $q$.

**Caso heterogéneo.** Si los tiempos son proporcionales al tamaño y los libros miden $(1,1,5,1,5,1)$
(dos libros grandes, como las novelas de Dickens junto a obras de teatro), $T_s=14$. Con $q=4$:

$$
\text{cíclico: } \ell=(1+5,\ 1+1,\ 5,\ 1)\ \Rightarrow\ \max\ell=6,\quad S=\tfrac{14}{6}\approx 2.33 .
$$

$$
\text{LPT: } \ell=(5,\ 5,\ 1+1,\ 1+1)\ \Rightarrow\ \max\ell=5,\quad S=\tfrac{14}{5}=2.8=\tfrac{T_s}{\max_i t_i}.
$$

En el segundo caso se alcanza la cota, así que ningún reparto puede hacerlo mejor.

## 6. Reparto LPT

*Longest Processing Time first*: ordenar los libros de mayor a menor tamaño y asignar cada uno
al proceso con menos carga acumulada. Es determinista, así que los $q$ procesos obtienen el mismo
reparto sin comunicarse. Graham (1969) demostró que su carga máxima cumple

$$
\max_r \ell_r^{\mathrm{LPT}}\ \le\ \left(\frac{4}{3}-\frac{1}{3q}\right)\max_r \ell_r^{\mathrm{óptimo}} .
$$

El tamaño se aproxima con `Content-Length` (petición HEAD). Cada proceso consulta sus libros
"cíclicos" y los tamaños se comparten con `MPI_Allreduce`. Ese costo ($T_h$) está dentro del
tiempo paralelo. Si un tamaño es desconocido se usa el promedio de los conocidos.

## 7. Qué se mide realmente

En las corridas con libros de Shakespeare, la descarga fue más del 99 % de $T_s$ (por ejemplo
24.41 s de 24.45 s) y el conteo menos del 1 %. Entonces:

- El trabajo repartible ($\sum d_i+\sum c_i$) es casi todo $T_s$, de modo que la parte secuencial
  (fusión en rank 0, milisegundos) casi no limita. Se gana por **concurrencia de descargas**, no por cómputo.
- El speed-up queda limitado por el balance de carga (secciones 5 y 6) y por la variación de la red.
  Con $k=6$, $q=4$ se observaron valores desde $0.61\times$ hasta $2.78\times$ en corridas
  consecutivas con la misma lista; con 6 copias del mismo libro, $4.85\times$.
- Por la variación de la red, el programa repite serial y paralelo $R$ veces y reporta la
  **mediana** de cada tiempo. La mediana es resistente a una corrida lenta aislada.

Por la misma razón, repetir un libro $k$ veces o usar libros de tamaño parecido ($k$ múltiplo de $q$)
da mejores speed-ups que una lista con un libro dominante.

## 8. Guía del código (`src/bow.cpp`)

| Función | Qué hace |
|---|---|
| `descargar`, `tamano` | libcurl (GET y HEAD) con un manejador por proceso; también lee rutas locales |
| `contar` | Definición 1: tokeniza y cuenta un libro |
| `agregar` | escribe una fila de $M$ en la matriz ordenada |
| `version_serial` | método serial (sección 4) |
| `repartir` | `cyclic` o `lpt` (sección 6) |
| `version_paralela` | tamaños, reparto, descarga y conteo, `MPI_Gatherv` y armado de $M$ |
| `main` | lee entradas, repite $R$ veces, reporta mediana, speed-up y tiempo por proceso |

## 9. Alcance y límites

- La tokenización es ASCII: los acentos separan palabras (irrelevante para textos en inglés).
- El speed-up es del programa completo con descarga; sin descarga (archivos ya en disco), el conteo
  de 6 libros toma centésimas de segundo y MPI no compensa su arranque.
- La cota de la sección 5 supone que $t_i$ es proporcional al tamaño; la red añade latencia fija por libro.
