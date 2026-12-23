/*
 * minishell.c — Basit komut yorumlayıcısı (Ödev 1)
 *
 * Derleme : gcc -Wall -Wextra -o minishell minishell.c
 * Çalıştır: ./minishell
 *
 * Desteklenen özellikler:
 *   - Harici komutlar: fork() + execvp() + waitpid()
 *   - Dahili komutlar: cd, exit
 *   - Boş satır → yeniden istem
 *   - EOF (Ctrl+D) → temiz çıkış
 *   - Hatalı komut / başarısız sistem çağrısı → hata mesajı,
 *     shell çalışmaya devam eder
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>   /* fork, execvp, chdir, pid_t */
#include <sys/wait.h> /* waitpid, WIFEXITED, WEXITSTATUS */
#include <errno.h>    /* errno, strerror */

/* ── Sabitler ─────────────────────────────────────────── */
#define MAX_LINE  1024  /* Maksimum girdi satırı uzunluğu  */
#define MAX_ARGS   128  /* Maksimum argüman sayısı         */
#define PROMPT    "Defne Saracel> "

/* ── parse_line ────────────────────────────────────────
 * Verilen satırı boşluk ve sekmelere göre parçalar.
 * argv[] dizisini doldurur; execvp için son eleman NULL.
 * Dönüş: argüman sayısı (0 = boş satır, -1 = hata).
 */
static int parse_line(char *line, char **argv)
{
    int argc = 0;
    char *token = strtok(line, " \t\n");

    while (token != NULL) {
        if (argc >= MAX_ARGS - 1) {
            fprintf(stderr,
                "minishell: çok fazla argüman (maksimum %d)\n",
                MAX_ARGS - 1);
            return -1;
        }
        argv[argc++] = token;
        token = strtok(NULL, " \t\n");
    }
    argv[argc] = NULL; /* execvp NULL-terminated dizi gerektirir */
    return argc;
}

/* ── run_builtin ───────────────────────────────────────
 * Dahili komutları (cd, exit) işler.
 * Dönüş: 1 → komut ele alındı, 0 → dahili değil.
 */
static int run_builtin(char **argv, int argc)
{
    /* exit: kabuğu temiz biçimde sonlandır */
    if (strcmp(argv[0], "exit") == 0) {
        exit(0);
    }

    /* cd: kabuğun kendi sürecinde chdir() çağrılmalı;
     * fork'lanmış bir çocukta çağrılsaydı ebeveynin
     * çalışma dizini değişmezdi.                        */
    if (strcmp(argv[0], "cd") == 0) {
        if (argc < 2) {
            fprintf(stderr, "cd: dizin argümanı eksik\n");
        } else if (chdir(argv[1]) != 0) {
            fprintf(stderr, "cd: %s: %s\n",
                    argv[1], strerror(errno));
        }
        return 1; /* "ben ele aldım" sinyali */
    }

    return 0; /* dahili komut değil */
}

/* ── run_external ──────────────────────────────────────
 * Harici bir komutu fork+exec+wait döngüsüyle çalıştırır.
 * Başarısız çocuk, kabuğun çalışmasını engellemez.
 */
static void run_external(char **argv)
{
    pid_t pid = fork();

    if (pid < 0) {
        /* fork() kendisi başarısız oldu */
        perror("minishell: fork");
        return;
    }

    if (pid == 0) {
        /* ── ÇOCUK SÜRECİ ─────────────────────────────
         * execvp, argv[0]'ı PATH üzerinde arar ve
         * başarı durumunda geri dönmez.                */
        execvp(argv[0], argv);

        /* execvp ancak başarısız olursa buraya düşer */
        fprintf(stderr, "minishell: %s: %s\n",
                argv[0], strerror(errno));
        exit(127); /* "komut bulunamadı" için geleneksel kod */
    }

    /* ── EBEVEYN SÜRECİ ───────────────────────────────
     * Sadece bu çocuğun bitmesini bekle (pid ile).     */
    int status;
    if (waitpid(pid, &status, 0) < 0) {
        perror("minishell: waitpid");
        return;
    }

    /* İsteğe bağlı: sıfırdan farklı çıkış kodunu bildir */
    if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        fprintf(stderr,
            "minishell: '%s' %d koduyla çıktı\n",
            argv[0], WEXITSTATUS(status));
    }
}

/* ── main ──────────────────────────────────────────────
 * Ana REPL döngüsü: oku → parçala → çalıştır → tekrar.
 */
int main(void)
{
    char  line[MAX_LINE];
    char *argv[MAX_ARGS];

    while (1) {
        /* İstemi yazdır ve arabellği hemen boşalt */
        printf(PROMPT);
        fflush(stdout);

        /* Satır oku; EOF (Ctrl+D) gelirse döngüyü kır */
        if (fgets(line, sizeof(line), stdin) == NULL) {
            printf("\n"); /* terminal satırını düzelt */
            break;
        }

        /* Satırı parçala */
        int argc = parse_line(line, argv);
        if (argc <= 0) {
            /* Boş satır veya ayrıştırma hatası:
             * yeni çocuk oluşturmadan yeniden istem göster */
            continue;
        }

        /* Önce dahili komut dene */
        if (run_builtin(argv, argc)) {
            continue;
        }

        /* Dahili değilse harici olarak çalıştır */
        run_external(argv);
    }

    return 0;
}
