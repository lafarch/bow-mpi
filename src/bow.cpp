// ============================================================================
// Bolsa de Palabras con MPI  -  Proyecto Clausura, Computo Paralelo y en la Nube
// ============================================================================
//
// USO
//   mpirun -np <q> ./bow <urls.txt> [salida.csv] [repeticiones=3] [reparto=lpt|cyclic]
//
//   q            numero de procesos (lo fija mpirun -np; scripts/run.sh lo recibe como 1er argumento)
//   urls.txt     una URL de texto plano por linea ('#' = comentario). Tambien acepta
//                rutas locales (lineas sin "://"), util para pruebas sin red.
//   salida.csv   matriz de bolsa de palabras: filas = libros, columnas = vocabulario
//   repeticiones se repite (serial + paralelo) y se reporta la MEDIANA, porque el
//                tiempo de descarga varia mucho entre corridas
//   reparto      como se asignan los libros a los procesos:
//                  lpt    (defecto) balancea por tamano del libro (ver abajo)
//                  cyclic el libro i va al proceso i mod q
//
// IDEA
//   La matriz es M[libro][palabra] = numero de veces que la palabra aparece en el libro.
//   Cada libro se cuenta de forma independiente, asi que el trabajo es
//   "embarazosamente paralelo": cada proceso descarga y cuenta SUS libros y al final
//   rank 0 reune los conteos parciales. Los conteos de un (libro, palabra) los produce
//   exactamente un proceso, por lo que unir los resultados no requiere sumar: el
//   resultado paralelo es identico al serial.
//
//   Casi todo el tiempo es descarga (red), no calculo; el paralelismo reduce el tiempo
//   porque varias descargas ocurren a la vez. El tiempo paralelo lo fija el proceso
//   mas cargado, por eso el reparto 'lpt' (Longest Processing Time first) asigna los
//   libros de mayor a menor tamano al proceso con menos carga acumulada.
//   Los tamanos se obtienen con una peticion HEAD (cada proceso consulta una parte y
//   se comparten con MPI_Allreduce). Ese costo se incluye en el tiempo paralelo.
//
// TIEMPOS
//   serial  : rank 0 descarga y cuenta los k libros, uno tras otro.
//   paralelo: todos los procesos, desde que empiezan hasta que rank 0 tiene la matriz.
//   speed-up = mediana(t_serial) / mediana(t_paralelo).
// ============================================================================

#include <mpi.h>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace std;

// vocabulario ordenado alfabeticamente -> conteo por libro (un entero por libro)
using Matriz = map<string, vector<int>>;

// ----------------------------------------------------------------------------
// Descarga (libcurl). Cada proceso reutiliza un mismo manejador para aprovechar
// conexiones abiertas (keep-alive), tanto en la version serial como en la paralela.
// ----------------------------------------------------------------------------
static CURL *g_curl = nullptr;

static size_t guardar(char *datos, size_t tam, size_t n, void *destino) {
    static_cast<string *>(destino)->append(datos, tam * n);
    return tam * n;
}

// Devuelve el manejador con las opciones comunes (curl_easy_reset conserva conexiones).
static CURL *manejador() {
    if (!g_curl) g_curl = curl_easy_init();
    curl_easy_reset(g_curl);
    curl_easy_setopt(g_curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(g_curl, CURLOPT_FAILONERROR, 1L);  // HTTP >= 400 cuenta como error
    curl_easy_setopt(g_curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(g_curl, CURLOPT_CONNECTTIMEOUT, 10L);
    // si la descarga va a menos de 10 KB/s durante 4 s se corta y se reintenta
    curl_easy_setopt(g_curl, CURLOPT_LOW_SPEED_LIMIT, 10000L);
    curl_easy_setopt(g_curl, CURLOPT_LOW_SPEED_TIME, 4L);
    curl_easy_setopt(g_curl, CURLOPT_USERAGENT, "bow-mpi/2.0 (curso computo paralelo)");
    return g_curl;
}

static bool es_local(const string &u) { return u.find("://") == string::npos; }

// Descarga el contenido de una URL (hasta 5 intentos, con pausa entre ellos) o lee un
// archivo local.
// Si no lo logra, aborta todo el programa con un mensaje claro.
static string descargar(const string &url) {
    if (es_local(url)) {
        ifstream f(url, ios::binary);
        ostringstream ss;
        ss << f.rdbuf();
        if (f && !ss.str().empty()) return ss.str();
        cerr << "No se pudo leer el archivo: " << url << "\n";
        MPI_Abort(MPI_COMM_WORLD, 1);
    }
    for (int intento = 1; intento <= 5; ++intento) {
        string cuerpo;
        CURL *c = manejador();
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, guardar);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &cuerpo);
        CURLcode r = curl_easy_perform(c);
        if (r == CURLE_OK && !cuerpo.empty()) return cuerpo;
        cerr << "Fallo la descarga (intento " << intento << "): " << url << " - "
             << curl_easy_strerror(r) << "\n";
        this_thread::sleep_for(chrono::seconds(intento));
    }
    MPI_Abort(MPI_COMM_WORLD, 1);
    return "";
}

// Tamano del libro en bytes (peticion HEAD); -1 si no se conoce.
static long long tamano(const string &url) {
    if (es_local(url)) {
        ifstream f(url, ios::binary | ios::ate);
        return f ? static_cast<long long>(f.tellg()) : -1;
    }
    CURL *c = manejador();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
    if (curl_easy_perform(c) != CURLE_OK) return -1;
    curl_off_t len = -1;
    curl_easy_getinfo(c, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
    return len;
}

// ----------------------------------------------------------------------------
// Conteo. Palabra = secuencia de >= 2 caracteres alfanumericos ASCII, en minusculas
// (parecido al CountVectorizer del ejemplo). Se descarta el encabezado y el pie de
// licencia de Project Gutenberg (lo que esta fuera de "*** START OF" y "*** END OF").
// ----------------------------------------------------------------------------
static unordered_map<string, int> contar(const string &texto) {
    size_t ini = 0, fin = texto.size();
    size_t a = texto.find("*** START OF");
    if (a != string::npos) {
        size_t nl = texto.find('\n', a);
        ini = (nl == string::npos) ? a : nl + 1;
    }
    size_t b = texto.find("*** END OF", ini);
    if (b != string::npos) fin = b;

    unordered_map<string, int> cuenta;
    string palabra;
    for (size_t i = ini; i < fin; ++i) {
        unsigned char ch = texto[i];
        if (isalnum(ch)) {
            palabra += static_cast<char>(tolower(ch));
        } else {
            if (palabra.size() >= 2) ++cuenta[palabra];
            palabra.clear();
        }
    }
    if (palabra.size() >= 2) ++cuenta[palabra];
    return cuenta;
}

// Escribe la columna del libro `libro` en la matriz global M (k = numero de libros).
static void agregar(Matriz &M, int libro, int k, const unordered_map<string, int> &cuenta) {
    for (const auto &par : cuenta) {
        auto it = M.find(par.first);
        if (it == M.end()) it = M.emplace(par.first, vector<int>(k, 0)).first;
        it->second[libro] = par.second;
    }
}

// ----------------------------------------------------------------------------
// Version SERIAL: un solo proceso, libro tras libro.
// t_desc / t_cont acumulan el tiempo de descarga y de conteo.
// ----------------------------------------------------------------------------
static Matriz version_serial(const vector<string> &urls, double &t_desc, double &t_cont) {
    int k = urls.size();
    Matriz M;
    t_desc = t_cont = 0;
    for (int i = 0; i < k; ++i) {
        double t0 = MPI_Wtime();
        string texto = descargar(urls[i]);
        double t1 = MPI_Wtime();
        agregar(M, i, k, contar(texto));
        double t2 = MPI_Wtime();
        t_desc += t1 - t0;
        t_cont += t2 - t1;
    }
    return M;
}

// ----------------------------------------------------------------------------
// Reparto: dueno[i] = proceso que se encarga del libro i. Es una funcion
// determinista de (tam, q), asi todos los procesos calculan el mismo reparto sin
// comunicarse.
//   cyclic: i mod q.
//   lpt   : libros de mayor a menor tamano, cada uno al proceso con menos carga.
// ----------------------------------------------------------------------------
static vector<int> repartir(const vector<long long> &tam, int q, bool lpt) {
    int k = tam.size();
    vector<int> dueno(k);
    if (!lpt) {
        for (int i = 0; i < k; ++i) dueno[i] = i % q;
        return dueno;
    }
    vector<int> orden(k);
    iota(orden.begin(), orden.end(), 0);
    stable_sort(orden.begin(), orden.end(), [&](int a, int b) { return tam[a] > tam[b]; });
    vector<long long> carga(q, 0);
    for (int i : orden) {
        int r = min_element(carga.begin(), carga.end()) - carga.begin();
        dueno[i] = r;
        carga[r] += tam[i];
    }
    return dueno;
}

// ----------------------------------------------------------------------------
// Version PARALELA (todos los procesos):
//   1. (solo lpt) cada proceso pide el tamano de sus libros "ciclicos" y se comparten
//      con MPI_Allreduce; tamanos desconocidos se sustituyen por el promedio.
//   2. se calcula el reparto y cada proceso descarga y cuenta sus libros.
//   3. cada proceso serializa sus conteos ("libro palabra cuenta\n") y rank 0 los
//      reune con MPI_Gatherv y construye la matriz (devuelta solo en rank 0).
// t_trabajo = segundos que tardo ESTE proceso en terminar sus libros (para ver el balance).
// ----------------------------------------------------------------------------
static Matriz version_paralela(const vector<string> &urls, int rank, int q, bool lpt,
                               double &t_trabajo) {
    int k = urls.size();
    double t0 = MPI_Wtime();

    vector<long long> tam(k, 0);
    if (lpt) {
        for (int i = rank; i < k; i += q) tam[i] = max(tamano(urls[i]), 0LL);
        MPI_Allreduce(MPI_IN_PLACE, tam.data(), k, MPI_LONG_LONG, MPI_SUM, MPI_COMM_WORLD);
        long long suma = 0;
        int n = 0;
        for (long long t : tam)
            if (t > 0) { suma += t; ++n; }
        long long promedio = n ? suma / n : 1;
        for (long long &t : tam)
            if (t <= 0) t = promedio;
    }
    vector<int> dueno = repartir(tam, q, lpt);

    ostringstream local;
    for (int i = 0; i < k; ++i) {
        if (dueno[i] != rank) continue;
        for (const auto &par : contar(descargar(urls[i])))
            local << i << ' ' << par.first << ' ' << par.second << '\n';
    }
    t_trabajo = MPI_Wtime() - t0;

    string buf = local.str();
    int mi_len = buf.size();
    vector<int> lens(q), desp(q, 0);
    MPI_Gather(&mi_len, 1, MPI_INT, lens.data(), 1, MPI_INT, 0, MPI_COMM_WORLD);

    vector<char> todo;
    if (rank == 0) {
        int total = 0;
        for (int r = 0; r < q; ++r) { desp[r] = total; total += lens[r]; }
        todo.resize(total);
    }
    MPI_Gatherv(buf.data(), mi_len, MPI_CHAR, todo.data(), lens.data(), desp.data(),
                MPI_CHAR, 0, MPI_COMM_WORLD);

    Matriz M;
    if (rank == 0) {
        istringstream in(string(todo.begin(), todo.end()));
        int libro, c;
        string palabra;
        while (in >> libro >> palabra >> c) {
            auto it = M.find(palabra);
            if (it == M.end()) it = M.emplace(palabra, vector<int>(k, 0)).first;
            it->second[libro] = c;
        }
    }
    return M;
}

// ----------------------------------------------------------------------------
// Salida y utilidades
// ----------------------------------------------------------------------------
static void escribir_csv(const string &ruta, const Matriz &M, int k) {
    ofstream out(ruta);
    if (!out) {
        cerr << "No se pudo escribir " << ruta << " (existe la carpeta?)\n";
        return;
    }
    out << "libro";
    for (const auto &par : M) out << ',' << par.first;
    out << '\n';
    for (int i = 0; i < k; ++i) {
        out << "libro" << (i + 1);
        for (const auto &par : M) out << ',' << par.second[i];
        out << '\n';
    }
}

static double mediana(vector<double> v) {
    sort(v.begin(), v.end());
    return v[v.size() / 2];
}

int main(int argc, char *argv[]) {
    MPI_Init(&argc, &argv);
    int rank, q;
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &q);

    if (argc < 2) {
        if (rank == 0)
            cerr << "Uso: mpirun -np <q> " << argv[0]
                 << " <urls.txt> [salida.csv] [repeticiones=3] [reparto=lpt|cyclic]\n";
        MPI_Finalize();
        return 1;
    }
    string salida = (argc > 2) ? argv[2] : "results/bow.csv";
    int reps = (argc > 3) ? atoi(argv[3]) : 3;
    if (reps < 1) reps = 1;
    string reparto = (argc > 4) ? argv[4] : "lpt";
    if (reparto != "lpt" && reparto != "cyclic") {
        if (rank == 0) cerr << "reparto debe ser 'lpt' o 'cyclic'\n";
        MPI_Finalize();
        return 1;
    }
    bool lpt = (reparto == "lpt");

    // rank 0 lee las URLs y las reparte a todos (broadcast de un solo string)
    string lista;
    if (rank == 0) {
        ifstream in(argv[1]);
        string linea;
        while (getline(in, linea)) {
            while (!linea.empty() && isspace(static_cast<unsigned char>(linea.back()))) linea.pop_back();
            if (!linea.empty() && linea[0] != '#') lista += linea + '\n';
        }
    }
    int len = lista.size();
    MPI_Bcast(&len, 1, MPI_INT, 0, MPI_COMM_WORLD);
    lista.resize(len);
    MPI_Bcast(&lista[0], len, MPI_CHAR, 0, MPI_COMM_WORLD);

    vector<string> urls;
    istringstream ls(lista);
    for (string u; getline(ls, u);) urls.push_back(u);
    int k = urls.size();
    if (k == 0) {
        if (rank == 0) cerr << "No hay URLs en " << argv[1] << "\n";
        MPI_Finalize();
        return 1;
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);

    // Se repite serial + paralelo `reps` veces y se reporta la mediana.
    Matriz M_serial, M_par;
    vector<double> ts, tp, td, tc, carga(q, 0.0);
    bool iguales = true;
    for (int rep = 0; rep < reps; ++rep) {
        // ---- serial (solo rank 0; los demas esperan)
        MPI_Barrier(MPI_COMM_WORLD);
        if (rank == 0) {
            double d, c, t0 = MPI_Wtime();
            M_serial = version_serial(urls, d, c);
            ts.push_back(MPI_Wtime() - t0);
            td.push_back(d);
            tc.push_back(c);
        }
        // ---- paralela (todos los procesos)
        MPI_Barrier(MPI_COMM_WORLD);
        double t0 = MPI_Wtime(), t_trab = 0;
        M_par = version_paralela(urls, rank, q, lpt, t_trab);
        MPI_Barrier(MPI_COMM_WORLD);
        tp.push_back(MPI_Wtime() - t0);
        MPI_Gather(&t_trab, 1, MPI_DOUBLE, carga.data(), 1, MPI_DOUBLE, 0, MPI_COMM_WORLD);
        if (rank == 0) iguales = iguales && (M_serial == M_par);
    }

    if (rank == 0) {
        escribir_csv(salida, M_par, k);
        double t_serial = mediana(ts), t_par = mediana(tp);
        double speedup = t_serial / t_par;
        cout << "Libros (k): " << k << "   Procesos (q): " << q << "   Reparto: " << reparto
             << "   Repeticiones: " << reps << "\n"
             << "Vocabulario: " << M_par.size() << " palabras\n"
             << "Serial   : " << t_serial << " s  (descarga " << mediana(td) << " s, conteo "
             << mediana(tc) << " s)   [mediana]\n"
             << "Paralelo : " << t_par << " s   [mediana]\n"
             << "Speed-up por repeticion:";
        for (int i = 0; i < reps; ++i) cout << ' ' << ts[i] / tp[i] << 'x';
        cout << "\nSpeed-up : " << speedup << "x  (eficiencia " << speedup / q << ")"
             << (speedup > 1.2 ? "" : "  (< 1.2x)") << "\n"
             << "Tiempo por proceso (ultima repeticion, s):";
        for (int r = 0; r < q; ++r) cout << ' ' << carga[r];
        cout << "\nResultados " << (iguales ? "IGUALES" : "DIFERENTES")
             << " entre serial y paralelo. CSV: " << salida << "\n";
    }

    if (g_curl) curl_easy_cleanup(g_curl);
    curl_global_cleanup();
    MPI_Finalize();
    return 0;
}
