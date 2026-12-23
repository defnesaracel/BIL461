/*
 * fsprobe.c - BIL461 Ödev 3: Dosya Sistemleri
 *
 * Derleme   : cc -Wall -Wextra -o fsprobe fsprobe.c
 * Çalıştırma: ./fsprobe
 */

/* lstat(), symlink(), mkdtemp() gibi fonksiyonların bildirimlerini açar. */
#define _XOPEN_SOURCE 700   /* Linux */
#define _DARWIN_C_SOURCE    /* macOS */

#include <errno.h>          /* errno, ENOENT */
#include <fcntl.h>          /* open(), O_CREAT, ... */
#include <stdio.h>          /* printf(), perror(), snprintf() */
#include <stdlib.h>         /* mkdtemp(), EXIT_SUCCESS */
#include <string.h>         /* strlen() */
#include <sys/stat.h>       /* stat(), lstat(), struct stat */
#include <sys/statvfs.h>    /* statvfs(), struct statvfs */
#include <unistd.h>         /* write(), read(), link(), symlink(), unlink() */

#define YOL_BOYUTU 256
#define ORIJINAL_AD "orijinal.txt"
#define HARD_AD     "hardlink.txt"
#define SYM_AD      "symlink.txt"
#define ICERIK      "Merhaba dosya sistemi!\n"

/* st_mode içindeki dosya türünü yazıya çevirir. */
static const char *tur_adi(mode_t mode)
{
    if (S_ISREG(mode)) return "normal dosya";
    if (S_ISLNK(mode)) return "symbolic link";
    if (S_ISDIR(mode)) return "dizin";
    return "diğer";
}

/* st_mode içindeki 9 izin bitini "rw-r--r--" biçimine çevirir. */
static void izin_yazisi(mode_t mode, char yazi[10])
{
    const mode_t bitler[9] = {
        S_IRUSR, S_IWUSR, S_IXUSR,   /* dosya sahibi */
        S_IRGRP, S_IWGRP, S_IXGRP,   /* grup         */
        S_IROTH, S_IWOTH, S_IXOTH    /* diğerleri    */
    };
    const char harfler[] = "rwxrwxrwx";

    for (int i = 0; i < 9; i++)
        yazi[i] = (mode & bitler[i]) ? harfler[i] : '-';
    yazi[9] = '\0';
}

/* Bir struct stat içindeki temel metadata bilgilerini tek satırda yazar. */
static void metadata_yazdir(const char *baslik, const struct stat *st)
{
    printf("  %s -> tür: %s, inode: %llu, link sayısı: %llu, boyut: %lld byte\n",
           baslik,
           tur_adi(st->st_mode),
           (unsigned long long)st->st_ino,
           (unsigned long long)st->st_nlink,
           (long long)st->st_size);
}

/* Dosyayı verilen yol üzerinden açıp içeriğini okur. Başarı: 0, hata: -1 */
static int dosya_oku(const char *yol)
{
    char tampon[128];

    int fd = open(yol, O_RDONLY);
    if (fd == -1) {
        perror("  open (okuma)");
        return -1;
    }

    ssize_t okunan = read(fd, tampon, sizeof(tampon) - 1);
    if (okunan == -1) {
        perror("  read");
        close(fd);
        return -1;
    }
    tampon[okunan] = '\0';      /* read() sonuna '\0' koymaz */

    if (close(fd) == -1) {
        perror("  close");
        return -1;
    }

    printf("  Okunan veri (%zd byte): %s", okunan, tampon);
    return 0;
}

/* 1. Normal dosya oluştur, veri yaz, stat() ile boyut ve izinleri göster. */
static int normal_dosya_deneyi(const char *orijinal)
{
    struct stat st;
    char izinler[10];
    size_t uzunluk = strlen(ICERIK);

    printf("\n=== 1. Normal dosya ===\n");

    /* O_EXCL: dosya zaten varsa hata ver. 0644: rw-r--r-- */
    int fd = open(orijinal, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd == -1) {
        perror("open (oluşturma)");
        return -1;
    }

    ssize_t yazilan = write(fd, ICERIK, uzunluk);
    if (yazilan == -1) {
        perror("write");
        close(fd);
        return -1;
    }
    if ((size_t)yazilan != uzunluk) {
        fprintf(stderr, "Hata: verinin tamamı yazılamadı.\n");
        close(fd);
        return -1;
    }
    if (close(fd) == -1) {
        perror("close");
        return -1;
    }

    if (stat(orijinal, &st) == -1) {
        perror("stat (orijinal)");
        return -1;
    }

    izin_yazisi(st.st_mode, izinler);
    printf("Dosya boyutu: %lld byte; izinler: %s (sekizlik: %o)\n",
           (long long)st.st_size,
           izinler,
           (unsigned int)(st.st_mode & 0777));
    return 0;
}

/* 2. Hard link ve symbolic link oluştur, stat() ile lstat()'ı karşılaştır. */
static int link_deneyi(const char *orijinal, const char *hard, const char *sym)
{
    struct stat st;

    printf("\n=== 2. Hard link ve symbolic link ===\n");

    /* Hard link: aynı inode'a ikinci bir isim. */
    if (link(orijinal, hard) == -1) {
        perror("link");
        return -1;
    }

    /*
     * Symbolic link: içinde hedefin YOLU yazan ayrı bir dosya.
     * Göreli hedef ("orijinal.txt"), linkin bulunduğu dizine göre çözülür.
     */
    if (symlink(ORIJINAL_AD, sym) == -1) {
        perror("symlink");
        return -1;
    }
    printf("Oluşturuldu: %s (hard link), %s -> %s (symbolic link)\n",
           HARD_AD, SYM_AD, ORIJINAL_AD);

    const char *yollar[3] = { orijinal, hard, sym };
    const char *adlar[3]  = { "Orijinal", "Hard link", "Symbolic link" };

    for (int i = 0; i < 3; i++) {
        printf("%s:\n", adlar[i]);

        /* stat(): symbolic link ise linki TAKİP EDER, hedefi anlatır. */
        if (stat(yollar[i], &st) == -1) {
            perror("stat");
            return -1;
        }
        metadata_yazdir("stat() ", &st);

        /* lstat(): linki takip ETMEZ, linkin kendisini anlatır. */
        if (lstat(yollar[i], &st) == -1) {
            perror("lstat");
            return -1;
        }
        metadata_yazdir("lstat()", &st);
    }

    printf("Sonuç: symbolic link için stat() hedef dosyanın, "
           "lstat() linkin kendi metadata'sını verdi.\n");
    printf("Orijinal ve hard link için iki fonksiyonun sonucu aynıdır.\n");
    return 0;
}

/* 3. Üç ismin inode numarasını ve link sayısını yan yana göster. */
static int inode_deneyi(const char *orijinal, const char *hard, const char *sym)
{
    struct stat so, sh, ss;

    printf("\n=== 3. Inode ve link sayısı ===\n");

    /* lstat() kullanıyoruz: symbolic link'in KENDİ inode'unu görmek için. */
    if (lstat(orijinal, &so) == -1) {
        perror("lstat (orijinal)");
        return -1;
    }
    if (lstat(hard, &sh) == -1) {
        perror("lstat (hard link)");
        return -1;
    }
    if (lstat(sym, &ss) == -1) {
        perror("lstat (symbolic link)");
        return -1;
    }

    printf("Orijinal      : inode = %llu, link sayısı = %llu\n",
           (unsigned long long)so.st_ino, (unsigned long long)so.st_nlink);
    printf("Hard link     : inode = %llu, link sayısı = %llu\n",
           (unsigned long long)sh.st_ino, (unsigned long long)sh.st_nlink);
    printf("Symbolic link : inode = %llu, link sayısı = %llu\n",
           (unsigned long long)ss.st_ino, (unsigned long long)ss.st_nlink);

    /* Aynı dosya olup olmadığını anlamak için aygıt + inode karşılaştırılır. */
    printf("Orijinal ve hard link aynı inode'da mı? %s\n",
           (so.st_dev == sh.st_dev && so.st_ino == sh.st_ino) ? "EVET" : "HAYIR");
    printf("Orijinal ve symbolic link aynı inode'da mı? %s\n",
           (so.st_dev == ss.st_dev && so.st_ino == ss.st_ino) ? "EVET" : "HAYIR");
    return 0;
}

/* 4. Orijinal ismi sil; hard link ve symbolic link hâlâ çalışıyor mu? */
static int unlink_deneyi(const char *orijinal, const char *hard, const char *sym)
{
    struct stat st;

    printf("\n=== 4. unlink() sonrası erişim ===\n");

    if (unlink(orijinal) == -1) {
        perror("unlink (orijinal)");
        return -1;
    }
    printf("unlink(\"%s\") yapıldı.\n", ORIJINAL_AD);

    /* Hard link: veri hâlâ erişilebilir olmalı. */
    printf("\nHard link üzerinden erişim deneniyor:\n");
    if (dosya_oku(hard) == -1) {
        fprintf(stderr, "Beklenmeyen durum: hard link okunamadı.\n");
        return -1;
    }
    if (stat(hard, &st) == -1) {
        perror("stat (hard link)");
        return -1;
    }
    metadata_yazdir("stat() ", &st);
    printf("Hard link üzerinden erişim: BAŞARILI\n");

    /* Symbolic link: hedef isim artık yok, bu yüzden hata BEKLİYORUZ. */
    printf("\nSymbolic link üzerinden erişim deneniyor (hata beklenir):\n");
    if (dosya_oku(sym) == 0) {
        fprintf(stderr, "Beklenmeyen durum: symbolic link hâlâ okunabiliyor.\n");
        return -1;
    }
    if (stat(sym, &st) != -1 || errno != ENOENT) {
        fprintf(stderr, "Beklenmeyen durum: sKATMAtat() ENOENT vermedi.\n");
        return -1;
    }
    perror("  stat (symbolic link)");

    /* Linkin kendisi silinmedi; lstat() onu hâlâ görür. */
    if (lstat(sym, &st) == -1) {
        perror("lstat (symbolic link)");
        return -1;
    }
    metadata_yazdir("lstat()", &st);
    printf("Symbolic link üzerinden erişim: BAŞARISIZ "
           "(link duruyor ama hedefi yok: \"dangling link\")\n");
    return 0;
}

/* 5. Çalışma dizininin bulunduğu dosya sisteminin kapasitesini göster. */
static int kapasite_deneyi(const char *dizin)
{
    struct statvfs vfs;

    printf("\n=== 5. Dosya sistemi kapasitesi ===\n");

    if (statvfs(dizin, &vfs) == -1) {
        perror("statvfs");
        return -1;
    }

    /* Blok sayıları f_frsize birimindedir (f_bsize değil). */
    unsigned long long birim = vfs.f_frsize;
    unsigned long long toplam = vfs.f_blocks;
    unsigned long long bos = vfs.f_bfree;
    unsigned long long kullanilabilir = vfs.f_bavail;
    double gib = 1024.0 * 1024.0 * 1024.0;

    printf("Blok boyutu (f_bsize)           : %lu byte\n",
           (unsigned long)vfs.f_bsize);
    printf("Temel blok boyutu (f_frsize)    : %llu byte\n", birim);
    printf("Toplam blok (f_blocks)          : %llu\n", toplam);
    printf("Boş blok (f_bfree)              : %llu\n", bos);
    printf("Kullanılabilir blok (f_bavail)  : %llu\n", kullanilabilir);
    printf("Toplam kapasite                 : %.2f GiB\n",
           (double)toplam * (double)birim / gib);
    printf("Kullanılabilir kapasite         : %.2f GiB\n",
           (double)kullanilabilir * (double)birim / gib);
    return 0;
}

/* Tek bir dosyayı/linki siler. Zaten yoksa (ENOENT) bu bir sorun değildir. */
static int sil(const char *yol)
{
    if (unlink(yol) == -1 && errno != ENOENT) {
        perror(yol);
        return -1;
    }
    return 0;
}

/* Yalnızca bu programın oluşturduğu üç ismi ve geçici dizini siler. */
static int temizle(const char *dizin, const char *orijinal,
                   const char *hard, const char *sym)
{
    int sonuc = 0;

    printf("\n=== Temizlik ===\n");

    if (sil(sym) == -1) sonuc = -1;
    if (sil(hard) == -1) sonuc = -1;
    if (sil(orijinal) == -1) sonuc = -1;

    /* rmdir() yalnızca BOŞ dizini siler. */
    if (rmdir(dizin) == -1) {
        perror("rmdir");
        sonuc = -1;
    }

    if (sonuc == 0)
        printf("Geçici dosyalar ve dizin silindi.\n");
    return sonuc;
}

int main(void)
{
    /* mkdtemp() sondaki XXXXXX'i benzersiz karakterlerle DEĞİŞTİRİR. */
    char dizin[] = "/tmp/fsprobe_XXXXXX";
    char orijinal[YOL_BOYUTU];
    char hard[YOL_BOYUTU];
    char sym[YOL_BOYUTU];
    int cikis = EXIT_FAILURE;

    /* Tamponlamayı kapat: printf ve perror çıktıları doğru sırada görünsün. */
    setvbuf(stdout, NULL, _IONBF, 0);

    if (mkdtemp(dizin) == NULL) {
        perror("mkdtemp");
        return EXIT_FAILURE;
    }
    printf("Geçici çalışma dizini: %s\n", dizin);

    snprintf(orijinal, sizeof(orijinal), "%s/%s", dizin, ORIJINAL_AD);
    snprintf(hard, sizeof(hard), "%s/%s", dizin, HARD_AD);
    snprintf(sym, sizeof(sym), "%s/%s", dizin, SYM_AD);

    /* && sayesinde bir adım başarısız olursa sonrakiler çalışmaz. */
    if (normal_dosya_deneyi(orijinal) == 0 &&
        link_deneyi(orijinal, hard, sym) == 0 &&
        inode_deneyi(orijinal, hard, sym) == 0 &&
        unlink_deneyi(orijinal, hard, sym) == 0 &&
        kapasite_deneyi(dizin) == 0) {
        cikis = EXIT_SUCCESS;
    }

    /* Hata olsa da olmasa da temizlik yapılır. */
    if (temizle(dizin, orijinal, hard, sym) == -1)
        cikis = EXIT_FAILURE;

    return cikis;
}
