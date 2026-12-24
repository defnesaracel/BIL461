/*
 * minieditor.c - Is parcaciklariyla metin duzenleyici (BIL461 Odev 2)
 *
 * Derleme: gcc -O2 -Wall -Wextra -pthread -o minieditor minieditor.c
 */
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PROMPT "Defne Saracel> "

/* ------------------------------------------------------------------ */
/* Belge: bellekte satirlarin dinamik dizisi                           */
/* ------------------------------------------------------------------ */
typedef struct {
    char **lines;   /* her satir ayri malloc'lanmis, '\n' icermez */
    size_t count;   /* kullanilan satir sayisi */
    size_t cap;     /* ayrilmis kapasite */
} Document;

/* Paylasilan belge ve onu koruyan mutex.
 * doc ve doc_name'e YALNIZCA doc_mutex kilitliyken erisilir. */
static Document        doc = {NULL, 0, 0};
static char            doc_name[1024] = "";
static pthread_mutex_t doc_mutex = PTHREAD_MUTEX_INITIALIZER;

/* Belgenin sonuna bir satir ekler (metni kopyalar). Basari: 0, hata: -1.
 * Kilit yonetimi cagirana aittir. */
static int doc_add_line(Document *d, const char *text, size_t len)
{
    if (d->count == d->cap) {
        size_t new_cap = d->cap ? d->cap * 2 : 64;
        char **p = realloc(d->lines, new_cap * sizeof(char *));
        if (!p)
            return -1;
        d->lines = p;
        d->cap = new_cap;
    }
    char *copy = malloc(len + 1);
    if (!copy)
        return -1;
    memcpy(copy, text, len);
    copy[len] = '\0';
    d->lines[d->count++] = copy;
    return 0;
}

static void doc_free(Document *d)
{
    for (size_t i = 0; i < d->count; i++)
        free(d->lines[i]);
    free(d->lines);
    d->lines = NULL;
    d->count = d->cap = 0;
}

/* ------------------------------------------------------------------ */
/* Komutlar                                                            */
/* ------------------------------------------------------------------ */

/* open DOSYA: dosyayi once YEREL bir belgeye okur (kilit gerekmez, cunku
 * baska is parcacigi bu yerel belgeyi goremez), basarili olursa kilit
 * altinda paylasilan belgeyle degistirir. Boylece okuma hatasinda eski
 * belge bozulmaz ve kilit, yavas disk islemi boyunca tutulmaz. */
static void cmd_open(const char *name)
{
    if (*name == '\0') {
        fprintf(stderr, "Hata: kullanim: open DOSYA\n");
        return;
    }
    FILE *f = fopen(name, "r");
    if (!f) {
        fprintf(stderr, "Hata: '%s' acilamadi: %s\n", name, strerror(errno));
        return;
    }

    Document fresh = {NULL, 0, 0};
    char *buf = NULL;
    size_t bufcap = 0;
    ssize_t n;
    int failed = 0;

    while ((n = getline(&buf, &bufcap, f)) != -1) {
        if (n > 0 && buf[n - 1] == '\n')
            n--;
        if (n > 0 && buf[n - 1] == '\r')   /* Windows satir sonu */
            n--;
        if (doc_add_line(&fresh, buf, (size_t)n) != 0) {
            fprintf(stderr, "Hata: bellek yetersiz.\n");
            failed = 1;
            break;
        }
    }
    if (!failed && ferror(f)) {
        fprintf(stderr, "Hata: '%s' okunurken hata: %s\n", name, strerror(errno));
        failed = 1;
    }
    free(buf);
    fclose(f);

    if (failed) {
        doc_free(&fresh);
        return;
    }

    pthread_mutex_lock(&doc_mutex);
    Document old = doc;
    doc = fresh;
    snprintf(doc_name, sizeof doc_name, "%s", name);
    pthread_mutex_unlock(&doc_mutex);

    doc_free(&old);   /* eski belgeyi kilit disinda serbest birak */
    printf("'%s' acildi: %zu satir.\n", name, fresh.count);
}

/* append METIN: belgenin sonuna bir satir ekler. */
static void cmd_append(const char *text)
{
    if (*text == '\0') {
        fprintf(stderr, "Hata: kullanim: append METIN\n");
        return;
    }
    pthread_mutex_lock(&doc_mutex);
    int rc = doc_add_line(&doc, text, strlen(text));
    pthread_mutex_unlock(&doc_mutex);

    if (rc != 0)
        fprintf(stderr, "Hata: satir eklenemedi (bellek yetersiz).\n");
}

/* show: belgeyi numarali olarak yazdirir. */
static void cmd_show(void)
{
    pthread_mutex_lock(&doc_mutex);
    flockfile(stdout);
    if (doc.count == 0)
        printf("(belge bos)\n");
    for (size_t i = 0; i < doc.count; i++)
        printf("%4zu: %s\n", i + 1, doc.lines[i]);
    funlockfile(stdout);
    pthread_mutex_unlock(&doc_mutex);
}

/* save DOSYA: belgeyi dosyaya yazar. Yazma sirasinda belge degismesin
 * diye kilit tutulur. */
static void cmd_save(const char *name)
{
    if (*name == '\0') {
        fprintf(stderr, "Hata: kullanim: save DOSYA\n");
        return;
    }
    FILE *f = fopen(name, "w");
    if (!f) {
        fprintf(stderr, "Hata: '%s' acilamadi: %s\n", name, strerror(errno));
        return;
    }

    int err = 0;
    size_t count;
    pthread_mutex_lock(&doc_mutex);
    count = doc.count;
    for (size_t i = 0; i < doc.count; i++) {
        if (fputs(doc.lines[i], f) == EOF || fputc('\n', f) == EOF) {
            err = 1;
            break;
        }
    }
    pthread_mutex_unlock(&doc_mutex);

    if (fclose(f) != 0)
        err = 1;
    if (err)
        fprintf(stderr, "Hata: '%s' yazilirken hata olustu.\n", name);
    else
        printf("'%s' kaydedildi: %zu satir.\n", name, count);
}

/* ------------------------------------------------------------------ */
/* Analiz: "en benzer iki satir" (kelime duzeyinde Levenshtein)        */
/*                                                                     */
/* Her satir kelime dizisi olarak ele alinir. Iki satir arasindaki     */
/* mesafe, birini digerine donusturmek icin gereken en az kelime       */
/* ekleme/silme/degistirme sayisidir. TUM satir ciftleri karsilastirilir */
/* ve benzerligi (1 - mesafe/uzun_satirin_kelime_sayisi) en yuksek     */
/* olan cift bulunur. Yakin kopya (near-duplicate) tespiti icin kullanilir.*/
/* Hesap maliyeti ~ toplam_kelime^2 / 2 hucre; dosya boyutuyla karesel */
/* buyur, bu yuzden 1 MiB'lik dosyada saniyeler surer.                 */
/*                                                                     */
/* Analiz yalnizca kendisine verilen kopya uzerinde calisir; paylasilan*/
/* belgeye ve mutex'e HIC dokunmaz.                                    */
/* ------------------------------------------------------------------ */
typedef struct {
    size_t lines;       /* kopyadaki toplam satir sayisi */
    size_t nonempty;    /* en az bir kelime iceren satir sayisi */
    size_t words;       /* toplam kelime sayisi */
    size_t distinct;    /* farkli kelime sayisi */
    size_t best_i, best_j;  /* en benzer cift (0 tabanli, i < j) */
    size_t best_dist;       /* o ciftin kelime duzeyinde mesafesi */
    double best_sim;        /* 0..1 arasi benzerlik */
    int    found;           /* en az bir cift karsilastirildi mi */
    int    error;           /* bellek hatasi vb. */
} AnalysisResult;

/* Kelime -> tamsayi kimligi eslemesi (acik adresli hash tablosu).
 * Karsilastirmada dizgi yerine int karsilastirmak icin. */
typedef struct {
    char    **keys;
    uint32_t *ids;   /* 0 = bos yuva, aksi halde kimlik (1'den baslar) */
    size_t    cap;   /* 2'nin kuvveti */
    size_t    used;
} WordTable;

static uint64_t fnv1a(const char *s, size_t n)
{
    uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) {
        h ^= (unsigned char)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static int wt_init(WordTable *t, size_t cap)
{
    t->keys = calloc(cap, sizeof(char *));
    t->ids = calloc(cap, sizeof(uint32_t));
    t->cap = cap;
    t->used = 0;
    if (!t->keys || !t->ids) {
        free(t->keys);
        free(t->ids);
        return -1;
    }
    return 0;
}

static void wt_free(WordTable *t)
{
    for (size_t i = 0; i < t->cap; i++)
        free(t->keys[i]);
    free(t->keys);
    free(t->ids);
}

/* Kelimenin kimligini dondurur (yoksa ekler). Hata: 0. */
static uint32_t wt_id(WordTable *t, const char *w, size_t n)
{
    if ((t->used + 1) * 2 > t->cap) {     /* doluluk %50'yi gecerse buyut */
        WordTable bigger;
        if (wt_init(&bigger, t->cap * 2) != 0)
            return 0;
        for (size_t i = 0; i < t->cap; i++) {
            if (!t->ids[i])
                continue;
            size_t k = fnv1a(t->keys[i], strlen(t->keys[i])) & (bigger.cap - 1);
            while (bigger.ids[k])
                k = (k + 1) & (bigger.cap - 1);
            bigger.keys[k] = t->keys[i];
            bigger.ids[k] = t->ids[i];
        }
        bigger.used = t->used;
        free(t->keys);
        free(t->ids);
        *t = bigger;
    }
    size_t k = fnv1a(w, n) & (t->cap - 1);
    while (t->ids[k]) {
        if (strlen(t->keys[k]) == n && memcmp(t->keys[k], w, n) == 0)
            return t->ids[k];
        k = (k + 1) & (t->cap - 1);
    }
    char *copy = malloc(n + 1);
    if (!copy)
        return 0;
    memcpy(copy, w, n);
    copy[n] = '\0';
    t->keys[k] = copy;
    t->ids[k] = (uint32_t)(++t->used);
    return t->ids[k];
}

/* a[0..na) ve b[0..nb) kelime dizileri arasi Levenshtein mesafesi.
 * prev/cur en az nb+1 elemanli calisma satirlaridir. */
static size_t word_edit_distance(const uint32_t *a, size_t na,
                                 const uint32_t *b, size_t nb,
                                 size_t *prev, size_t *cur)
{
    for (size_t j = 0; j <= nb; j++)
        prev[j] = j;
    for (size_t i = 1; i <= na; i++) {
        cur[0] = i;
        uint32_t ai = a[i - 1];
        for (size_t j = 1; j <= nb; j++) {
            size_t sub = prev[j - 1] + (ai != b[j - 1]);
            size_t del = prev[j] + 1;
            size_t ins = cur[j - 1] + 1;
            size_t m = sub < del ? sub : del;
            cur[j] = m < ins ? m : ins;
        }
        size_t *tmp = prev; prev = cur; cur = tmp;
    }
    return prev[nb];
}

/* lines[0..n) uzerinde analizi calistirir. lines salt okunur kullanilir. */
static void analyze_lines(char *const *lines, size_t n, AnalysisResult *r)
{
    memset(r, 0, sizeof *r);
    r->lines = n;

    uint32_t **tok = calloc(n ? n : 1, sizeof(uint32_t *));
    size_t *ntok = calloc(n ? n : 1, sizeof(size_t));
    WordTable table;
    size_t maxtok = 0;
    if (!tok || !ntok || wt_init(&table, 1024) != 0) {
        free(tok);
        free(ntok);
        r->error = 1;
        return;
    }

    /* 1) Her satiri kelime kimlikleri dizisine cevir. */
    for (size_t i = 0; i < n && !r->error; i++) {
        const char *s = lines[i];
        size_t len = strlen(s);
        uint32_t *ids = malloc((len / 2 + 1) * sizeof(uint32_t));
        if (!ids) { r->error = 1; break; }
        size_t cnt = 0, p = 0;
        while (p < len) {
            while (p < len && isspace((unsigned char)s[p]))
                p++;
            size_t start = p;
            while (p < len && !isspace((unsigned char)s[p]))
                p++;
            if (p > start) {
                uint32_t id = wt_id(&table, s + start, p - start);
                if (!id) { r->error = 1; break; }
                ids[cnt++] = id;
            }
        }
        tok[i] = ids;
        ntok[i] = cnt;
        r->words += cnt;
        if (cnt) r->nonempty++;
        if (cnt > maxtok) maxtok = cnt;
    }
    r->distinct = table.used;

    /* 2) Tum cift (i<j) icin mesafe hesapla, en benzeri tut. */
    size_t *row1 = NULL, *row2 = NULL;
    if (!r->error) {
        row1 = malloc((maxtok + 1) * sizeof(size_t));
        row2 = malloc((maxtok + 1) * sizeof(size_t));
        if (!row1 || !row2)
            r->error = 1;
    }
    for (size_t i = 0; i < n && !r->error; i++) {
        if (ntok[i] == 0)
            continue;
        for (size_t j = i + 1; j < n; j++) {
            if (ntok[j] == 0)
                continue;
            size_t d = word_edit_distance(tok[i], ntok[i], tok[j], ntok[j],
                                          row1, row2);
            size_t longer = ntok[i] > ntok[j] ? ntok[i] : ntok[j];
            double sim = 1.0 - (double)d / (double)longer;
            if (!r->found || sim > r->best_sim) {
                r->found = 1;
                r->best_sim = sim;
                r->best_dist = d;
                r->best_i = i;
                r->best_j = j;
            }
        }
    }

    free(row1);
    free(row2);
    for (size_t i = 0; i < n; i++)
        free(tok[i]);
    free(tok);
    free(ntok);
    wt_free(&table);
}

/* Paylasilan belgenin tutarli bir derin kopyasini alir. Kopya sirasinda
 * doc_mutex tutulur; fonksiyondan donerken kilit BIRAKILMISTIR.
 * Basari: kopya dizisi (n_out'a satir sayisi), hata: NULL ve *err=1. */
static char **snapshot_document(size_t *n_out, int *err)
{
    *err = 0;
    pthread_mutex_lock(&doc_mutex);
    size_t n = doc.count;
    char **copy = calloc(n ? n : 1, sizeof(char *));
    if (copy) {
        for (size_t i = 0; i < n; i++) {
            copy[i] = strdup(doc.lines[i]);
            if (!copy[i]) {
                for (size_t k = 0; k < i; k++)
                    free(copy[k]);
                free(copy);
                copy = NULL;
                break;
            }
        }
    }
    pthread_mutex_unlock(&doc_mutex);

    if (!copy)
        *err = 1;
    *n_out = n;
    return copy;
}

static void free_snapshot(char **copy, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(copy[i]);
    free(copy);
}

static double now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void print_result(const char *label, const AnalysisResult *r,
                         char *const *lines, double seconds)
{
    if (r->error) {
        fprintf(stderr, "Hata: analiz sirasinda bellek yetersiz.\n");
        return;
    }
    printf("%s: %zu satir (%zu dolu), %zu kelime, %zu farkli kelime.\n",
           label, r->lines, r->nonempty, r->words, r->distinct);
    if (!r->found) {
        printf("  Karsilastirilacak en az iki dolu satir yok.\n");
    } else {
        printf("  En benzer satirlar: %zu ve %zu, kelime mesafesi %zu, benzerlik %%%.1f\n",
               r->best_i + 1, r->best_j + 1, r->best_dist, r->best_sim * 100.0);
        printf("    %zu: %.70s\n", r->best_i + 1, lines[r->best_i]);
        printf("    %zu: %.70s\n", r->best_j + 1, lines[r->best_j]);
    }
    printf("  Analiz suresi: %.3f saniye\n", seconds);
}

/* analyze-sync: analizi ANA is parcacigin'da calistirir; bitene kadar
 * komut dongusu bloke olur. */
static void cmd_analyze_sync(void)
{
    size_t n;
    int err;
    char **copy = snapshot_document(&n, &err);
    if (err) {
        fprintf(stderr, "Hata: belge kopyalanamadi (bellek yetersiz).\n");
        return;
    }
    AnalysisResult r;
    double t0 = now_seconds();
    analyze_lines(copy, n, &r);
    double dt = now_seconds() - t0;
    print_result("Eszamanli analiz sonucu", &r, copy, dt);
    free_snapshot(copy, n);
}

/* ------------------------------------------------------------------ */
/* analyze: analizi ayri bir is parcaciginda calistirir                */
/* ------------------------------------------------------------------ */
/* Analiz is parcaciginin durumu state_mutex ile korunur:
 *  analysis_running : is parcacigi hala calisiyor mu?
 *  snapshot_taken   : is parcacigi belge kopyasini aldi mi? */
static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  snap_cond = PTHREAD_COND_INITIALIZER;
static int             analysis_running = 0;
static int             snapshot_taken = 0;
static pthread_t       worker;
static int             worker_created = 0;  /* yalnizca ana is parcacigi kullanir:
                                               join edilmemis is parcacigi var mi? */

static void *analysis_thread(void *unused)
{
    (void)unused;

    /* 1) Belgenin tutarli kopyasini doc_mutex altinda al, kilidi birak. */
    size_t n;
    int err;
    char **copy = snapshot_document(&n, &err);

    /* Ana is parcacigina "kopya alindi" haberini ver. */
    pthread_mutex_lock(&state_mutex);
    snapshot_taken = 1;
    pthread_cond_signal(&snap_cond);
    pthread_mutex_unlock(&state_mutex);

    if (err) {
        flockfile(stdout);
        fprintf(stderr, "\nHata: belge kopyalanamadi (bellek yetersiz).\n");
        fputs(PROMPT, stdout);
        fflush(stdout);
        funlockfile(stdout);
    } else {
        /* 2) Analiz yalnizca kopya uzerinde, KILIDI TUTMADAN calisir. */
        AnalysisResult r;
        double t0 = now_seconds();
        analyze_lines(copy, n, &r);
        double dt = now_seconds() - t0;

        flockfile(stdout);      /* sonuc blogu baska ciktilarla karismasin */
        putchar('\n');
        print_result("Analiz sonucu", &r, copy, dt);
        fputs(PROMPT, stdout);
        fflush(stdout);
        funlockfile(stdout);
        free_snapshot(copy, n);
    }

    pthread_mutex_lock(&state_mutex);
    analysis_running = 0;
    pthread_mutex_unlock(&state_mutex);
    return NULL;
}

/* Bitmis (veya calisan) is parcacigini bekler ve kaynaklarini serbest birakir. */
static void join_worker(void)
{
    if (!worker_created)
        return;
    int rc = pthread_join(worker, NULL);
    if (rc != 0)
        fprintf(stderr, "Hata: pthread_join basarisiz: %s\n", strerror(rc));
    worker_created = 0;
}

static void cmd_analyze(void)
{
    pthread_mutex_lock(&state_mutex);
    int running = analysis_running;
    pthread_mutex_unlock(&state_mutex);
    if (running) {
        fprintf(stderr, "Hata: bir analiz zaten calisiyor; bitmesini bekleyin.\n");
        return;
    }

    join_worker();      /* onceki (bitmis) analizin is parcacigini topla */

    pthread_mutex_lock(&state_mutex);
    analysis_running = 1;
    snapshot_taken = 0;
    pthread_mutex_unlock(&state_mutex);

    int rc = pthread_create(&worker, NULL, analysis_thread, NULL);
    if (rc != 0) {      /* pthread fonksiyonlari errno degil hata kodu dondurur */
        pthread_mutex_lock(&state_mutex);
        analysis_running = 0;
        pthread_mutex_unlock(&state_mutex);
        fprintf(stderr, "Hata: is parcacigi olusturulamadi: %s\n", strerror(rc));
        return;
    }
    worker_created = 1;

    /* Is parcacigi belgenin kopyasini alana kadar bekle. Boylece kullanici
     * 'analyze' ardindan hemen 'append' yazsa bile analiz, 'analyze' yazildigi
     * andaki belgeyi gorur. Kopya hizlidir; asil analiz beklenmez. */
    pthread_mutex_lock(&state_mutex);
    while (!snapshot_taken)
        pthread_cond_wait(&snap_cond, &state_mutex);
    pthread_mutex_unlock(&state_mutex);

    printf("Analiz baslatildi. Yeni komut girebilirsiniz.\n");
}

/* ------------------------------------------------------------------ */
/* Komut dongusu                                                       */
/* ------------------------------------------------------------------ */
int main(void)
{
    char *line = NULL;
    size_t cap = 0;

    for (;;) {
        printf(PROMPT);
        fflush(stdout);

        ssize_t n = getline(&line, &cap, stdin);
        if (n == -1)        /* EOF (Ctrl-D) */
            break;
        if (n > 0 && line[n - 1] == '\n')
            line[--n] = '\0';

        /* ilk kelime = komut, geri kalani = arguman */
        char *cmd = line;
        while (*cmd == ' ' || *cmd == '\t')
            cmd++;
        if (*cmd == '\0')
            continue;
        char *arg = cmd;
        while (*arg && *arg != ' ' && *arg != '\t')
            arg++;
        if (*arg) {
            *arg++ = '\0';
            /* komuttan sonraki TEK ayirici bosluk atlanir; metnin kalani
             * (ic bosluklar dahil) oldugu gibi korunur. DOSYA argumanlari
             * icin bastaki fazla bosluklar da atlanir (asagida). */
        }

        if (strcmp(cmd, "append") == 0) {
            cmd_append(arg);
        } else if (strcmp(cmd, "open") == 0 || strcmp(cmd, "save") == 0) {
            while (*arg == ' ' || *arg == '\t')
                arg++;
            if (cmd[0] == 'o')
                cmd_open(arg);
            else
                cmd_save(arg);
        } else if (strcmp(cmd, "show") == 0) {
            cmd_show();
        } else if (strcmp(cmd, "analyze-sync") == 0) {
            cmd_analyze_sync();
        } else if (strcmp(cmd, "analyze") == 0) {
            cmd_analyze();
        } else if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) {
            break;
        } else {
            fprintf(stderr, "Hata: gecersiz komut '%s'. Komutlar: open, append, "
                            "show, save, analyze-sync, analyze, quit\n", cmd);
        }
    }

    free(line);

    /* Calisan analiz varsa bitmesini bekle (pthread_join). */
    pthread_mutex_lock(&state_mutex);
    int still_running = analysis_running;
    pthread_mutex_unlock(&state_mutex);
    if (still_running)
        printf("Calisan analizin bitmesi bekleniyor...\n");
    join_worker();

    pthread_mutex_lock(&doc_mutex);
    doc_free(&doc);
    pthread_mutex_unlock(&doc_mutex);
    return 0;
}
