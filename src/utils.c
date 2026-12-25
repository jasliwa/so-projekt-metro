/*
 * utils.c - funkcje pomocnicze: bledy, czekanie, czytanie argumentow i walidacja
 */

#include "common.h"
#include "config.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

/* ==========================================================================
 * 1. Obsluga bledow i proste narzedzia
 * ========================================================================== */

// Wypisuje blad systemowy przez perror() wraz z numerem errno i konczy proces
void blad_krytyczny(const char *opis) {
    int kod_bledu = errno;
    const char *tekst_opisu = "nieznana operacja";
    if (opis != NULL) {
        tekst_opisu = opis;
    }

    fprintf(stderr, "%s[BLAD KRYTYCZNY]%s (errno=%d) ", KOLOR_BLAD, KOLOR_RESET, kod_bledu);
    errno = kod_bledu;
    perror(tekst_opisu);
    exit(EXIT_FAILURE);
}

// Wypisuje ostrzezenie przez perror() wraz z numerem errno, ale pozwala programowi dzialac dalej
void ostrzezenie_systemowe(const char *opis) {
    int kod_bledu = errno;
    const char *tekst_opisu = "nieznana operacja";
    if (opis != NULL) {
        tekst_opisu = opis;
    }

    fprintf(stderr, "%s[OSTRZEZENIE]%s (errno=%d) ", KOLOR_OSTRZEZENIE, KOLOR_RESET, kod_bledu);
    errno = kod_bledu;
    perror(tekst_opisu);
}

// Bezpieczne czekanie na podana liczbe milisekund (bez obciazania CPU)
int czekaj_ms(long ms) {
    if (ms <= 0) {
        return 0; // nie ma na co czekac
    }

    // nanosleep() wymaga rozbicia czasu na pelne sekundy (tv_sec) i nanosekundy (tv_nsec)
    struct timespec do_przespania; // ile czasu chcemy spac
    struct timespec pozostalo; // tu Linux wpisze reszte czasu, gdyby przerwal sygnal
    do_przespania.tv_sec  = ms / 1000; // pelne sekundy (np. 1500 ms -> 1 s)
    do_przespania.tv_nsec = (ms % 1000) * 1000000L; // reszta ms zamieniona na nanosekundy (1 ms = 1 mln ns)

    // Jesli w trakcie spania przerwie nas sygnal (EINTR), dospij reszte czasu
    while (nanosleep(&do_przespania, &pozostalo) == -1) {
        if (errno == EINTR) {
            do_przespania = pozostalo; // przestawiamy budzik na brakujaca koncowke
            continue;
        }
        ostrzezenie_systemowe("nanosleep");
        return -1;
    }
    return 0;
}

// Przelicza czas symulacji przez skale przyspieszenia (-s) i wywoluje czekaj_ms()
int czekaj_symulacji_ms(long ms, int skala_czasu) {
    if (ms <= 0) {
        return 0;
    }
    if (skala_czasu < MIN_SKALA_CZASU) {
        skala_czasu = MIN_SKALA_CZASU; // zabezpieczenie przed dzieleniem przez 0 lub liczbe ujemna
    }

    long rzeczywiste_ms = ms / skala_czasu; // np. 6000 ms / 4 = 1500 ms
    if (rzeczywiste_ms < 1) {
        rzeczywiste_ms = 1; // zawsze min. 1 ms, zeby proces nie pominal uspienia przy duzej skali
    }
    return czekaj_ms(rzeczywiste_ms); // przekazujemy wyliczony czas do nanosleep()
}

// Zamienia typ Kierunek na tekst do wyswietlenia w logach
const char *kierunek_na_tekst(Kierunek k) {
    switch (k) {
        case KIERUNEK_A:    return "A";
        case KIERUNEK_B:    return "B";
        case KIERUNEK_BRAK:
        default:            return "BRAK";
    }
}

/* ==========================================================================
 * 2. Zamiana tekstu na liczbe
 * ========================================================================== */

// Zamienia tekst na liczbe int; odrzuca litery (np. "10abc") i za duze liczby
static int tekst_na_int(const char *tekst, int *wynik) {
    if (tekst == NULL || *tekst == '\0' || wynik == NULL) {
        return -1;
    }

    errno = 0;
    char *koniec = NULL;
    long liczba = strtol(tekst, &koniec, 10);

    // Sprawdzamy, czy liczba nie wyszla poza zakres typu int
    if (errno == ERANGE || liczba < INT_MIN || liczba > INT_MAX) {
        return -1;
    }
    // Sprawdzamy, czy po cyfrach nie zostaly zadne smieci (np. litery)
    if (koniec == tekst || *koniec != '\0') {
        return -1;
    }

    *wynik = (int)liczba;
    return 0;
}

/* ==========================================================================
 * 3. Konfiguracja: ustawienia domyslne, flagi z konsoli i walidacja
 * ========================================================================== */

void ustaw_domyslna_konfiguracje(Konfiguracja *cfg) {
    if (cfg == NULL) {
        return;
    }

    cfg->liczba_pociagow   = DOMYSLNIE_POCIAGOW;
    cfg->pojemnosc_pociagu = DOMYSLNIE_POJEMNOSC;
    cfg->max_rowerow       = DOMYSLNIE_MAX_ROWEROW;
    cfg->czas_postoju_s    = DOMYSLNIE_CZAS_POSTOJU_S;
    cfg->czas_kursu_a_min  = DOMYSLNIE_KURS_A_MIN_S;
    cfg->czas_kursu_a_max  = DOMYSLNIE_KURS_A_MAX_S;
    cfg->czas_kursu_b_min  = DOMYSLNIE_KURS_B_MIN_S;
    cfg->czas_kursu_b_max  = DOMYSLNIE_KURS_B_MAX_S;
    cfg->liczba_pasazerow  = DOMYSLNIE_PASAZEROW;
    cfg->czas_symulacji_s  = DOMYSLNIE_CZAS_SYMULACJI_S;
    cfg->skala_czasu       = DOMYSLNA_SKALA_CZASU;
    cfg->uzyj_kolorow      = true;

    snprintf(cfg->plik_logow, sizeof(cfg->plik_logow), "%s", DOMYSLNY_PLIK_LOGOW);
}

void wypisz_pomoc(const char *nazwa_programu) {
    const char *prog = (nazwa_programu != NULL) ? nazwa_programu : "./bin/main";
    printf(
        "Uzycie: %s [opcje]\n"
        "\n"
        "Symulacja stacji metra (Systemy Operacyjne - Temat 11).\n"
        "\n"
        "Dostepne opcje:\n"
        "  -n <N>      Liczba pociagow [%d..%d] (domyslnie: %d)\n"
        "  -p <P>      Pojemnosc pociagu [%d..%d] (domyslnie: %d)\n"
        "  -r <R>      Max liczba rowerow w pociagu [0..P] (domyslnie: %d)\n"
        "  -t <T>      Czas postoju na stacji w sekundach [%d..%d] (domyslnie: %d)\n"
        "  -m <M>      Liczba pasazerow [0..%d, 0=bez limitu] (domyslnie: %d)\n"
        "  -d <S>      Limit czasu symulacji w sekundach [0=brak] (domyslnie: %d)\n"
        "  -s <skala>  Przyspieszenie czasu symulacji [%d..%d] (domyslnie: %dx)\n"
        "  -l <plik>   Plik do zapisu logow (domyslnie: %s)\n"
        "  -C          Wylacz kolory w terminalu\n"
        "  -h          Wyswietl te pomoc i zakoncz\n",
        prog,
        MIN_POCIAGOW, MAX_POCIAGOW, DOMYSLNIE_POCIAGOW,
        MIN_POJEMNOSC, MAX_POJEMNOSC, DOMYSLNIE_POJEMNOSC,
        DOMYSLNIE_MAX_ROWEROW,
        MIN_CZAS_POSTOJU_S, MAX_CZAS_POSTOJU_S, DOMYSLNIE_CZAS_POSTOJU_S,
        MAX_PASAZEROW, DOMYSLNIE_PASAZEROW,
        DOMYSLNIE_CZAS_SYMULACJI_S,
        MIN_SKALA_CZASU, MAX_SKALA_CZASU, DOMYSLNA_SKALA_CZASU,
        DOMYSLNY_PLIK_LOGOW
    );
}

// Czyta opcje podane przy uruchamianiu programu (np. ./bin/main -n 4 -p 10)
int wczytaj_argumenty(int argc, char *argv[], Konfiguracja *cfg) {
    if (cfg == NULL) {
        return -1;
    }

    int opcja;
    optind = 1; // resetuje indeks funkcji getopt na poczatek

    while ((opcja = getopt(argc, argv, "n:p:r:t:m:d:s:l:Ch")) != -1) {
        switch (opcja) {
            case 'n':
                if (tekst_na_int(optarg, &cfg->liczba_pociagow) != 0) {
                    fprintf(stderr, "Blad: niepoprawna liczba pociagow (-n): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 'p':
                if (tekst_na_int(optarg, &cfg->pojemnosc_pociagu) != 0) {
                    fprintf(stderr, "Blad: niepoprawna pojemnosc pociagu (-p): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 'r':
                if (tekst_na_int(optarg, &cfg->max_rowerow) != 0) {
                    fprintf(stderr, "Blad: niepoprawna liczba rowerow (-r): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 't':
                if (tekst_na_int(optarg, &cfg->czas_postoju_s) != 0) {
                    fprintf(stderr, "Blad: niepoprawny czas postoju (-t): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 'm':
                if (tekst_na_int(optarg, &cfg->liczba_pasazerow) != 0) {
                    fprintf(stderr, "Blad: niepoprawna liczba pasazerow (-m): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 'd':
                if (tekst_na_int(optarg, &cfg->czas_symulacji_s) != 0) {
                    fprintf(stderr, "Blad: niepoprawny czas symulacji (-d): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 's':
                if (tekst_na_int(optarg, &cfg->skala_czasu) != 0) {
                    fprintf(stderr, "Blad: niepoprawna skala przyspieszenia (-s): '%s'\n", optarg);
                    return -1;
                }
                break;
            case 'l':
                if (optarg[0] == '\0' || strlen(optarg) >= sizeof(cfg->plik_logow)) {
                    fprintf(stderr, "Blad: niepoprawna lub za dluga sciezka pliku logow (-l)\n");
                    return -1;
                }
                snprintf(cfg->plik_logow, sizeof(cfg->plik_logow), "%s", optarg);
                break;
            case 'C':
                cfg->uzyj_kolorow = false;
                break;
            case 'h':
                wypisz_pomoc(argv[0]);
                return 1;
            default:
                fprintf(stderr, "Wpisz '%s -h' zeby zobaczyc dostepne opcje.\n", argv[0]);
                return -1;
        }
    }

    // Jesli uzytkownik dopisal cos luzem bez flagi (np. ./bin/main cos), zglaszamy blad
    if (optind < argc) {
        fprintf(stderr, "Blad: nieznany argument: '%s'\n", argv[optind]);
        return -1;
    }

    return 0;
}

// Sprawdza poprawnosc parametrow oraz limit procesow uzytkownika w systemie Linux
int sprawdz_konfiguracje(const Konfiguracja *cfg) {
    if (cfg == NULL) {
        return -1;
    }

    if (cfg->liczba_pociagow < MIN_POCIAGOW || cfg->liczba_pociagow > MAX_POCIAGOW) {
        fprintf(stderr, "Blad walidacji: liczba pociagow N=%d musi byc w zakresie [%d..%d].\n",
                cfg->liczba_pociagow, MIN_POCIAGOW, MAX_POCIAGOW);
        return -1;
    }

    if (cfg->pojemnosc_pociagu < MIN_POJEMNOSC || cfg->pojemnosc_pociagu > MAX_POJEMNOSC) {
        fprintf(stderr, "Blad walidacji: pojemnosc pociagu P=%d musi byc w zakresie [%d..%d].\n",
                cfg->pojemnosc_pociagu, MIN_POJEMNOSC, MAX_POJEMNOSC);
        return -1;
    }

    if (cfg->max_rowerow < 0 || cfg->max_rowerow > cfg->pojemnosc_pociagu) {
        fprintf(stderr, "Blad walidacji: liczba rowerow R=%d musi spelniac warunek 0 <= R <= P (%d).\n",
                cfg->max_rowerow, cfg->pojemnosc_pociagu);
        return -1;
    }

    if (cfg->czas_postoju_s < MIN_CZAS_POSTOJU_S || cfg->czas_postoju_s > MAX_CZAS_POSTOJU_S) {
        fprintf(stderr, "Blad walidacji: czas postoju T=%d musi byc w zakresie [%d..%d] s.\n",
                cfg->czas_postoju_s, MIN_CZAS_POSTOJU_S, MAX_CZAS_POSTOJU_S);
        return -1;
    }

    if (cfg->czas_kursu_a_min < MIN_CZAS_KURSU_S ||
        cfg->czas_kursu_a_min > cfg->czas_kursu_a_max ||
        cfg->czas_kursu_a_max > MAX_CZAS_KURSU_S) {
        fprintf(stderr, "Blad walidacji: niepoprawny zakres czasu kursu A [%d..%d].\n",
                cfg->czas_kursu_a_min, cfg->czas_kursu_a_max);
        return -1;
    }

    if (cfg->czas_kursu_b_min < MIN_CZAS_KURSU_S ||
        cfg->czas_kursu_b_min > cfg->czas_kursu_b_max ||
        cfg->czas_kursu_b_max > MAX_CZAS_KURSU_S) {
        fprintf(stderr, "Blad walidacji: niepoprawny zakres czasu kursu B [%d..%d].\n",
                cfg->czas_kursu_b_min, cfg->czas_kursu_b_max);
        return -1;
    }

    if (cfg->liczba_pasazerow < 0 || cfg->liczba_pasazerow > MAX_PASAZEROW) {
        fprintf(stderr, "Blad walidacji: liczba pasazerow M=%d musi byc w zakresie [0..%d].\n",
                cfg->liczba_pasazerow, MAX_PASAZEROW);
        return -1;
    }

    if (cfg->czas_symulacji_s < 0) {
        fprintf(stderr, "Blad walidacji: czas symulacji (-d) nie moze byc ujemny.\n");
        return -1;
    }

    if (cfg->skala_czasu < MIN_SKALA_CZASU || cfg->skala_czasu > MAX_SKALA_CZASU) {
        fprintf(stderr, "Blad walidacji: skala przyspieszenia (-s) = %d musi byc w zakresie [%d..%d].\n",
                cfg->skala_czasu, MIN_SKALA_CZASU, MAX_SKALA_CZASU);
        return -1;
    }

    // Sprawdzamy limit procesow w systemie (odpowiednik komendy ulimit -u na torusie)
#ifdef RLIMIT_NPROC
    struct rlimit limit;
    if (getrlimit(RLIMIT_NPROC, &limit) == -1) {
        ostrzezenie_systemowe("getrlimit(RLIMIT_NPROC)");
    } else if (limit.rlim_cur != RLIM_INFINITY) {
        unsigned long potrzebne_stale = (unsigned long)(STALE_PROCESY_SYSTEMU + cfg->liczba_pociagow);
        unsigned long bezpieczny_limit = (limit.rlim_cur > ZAPAS_PROCESOW_TORUS)
                                             ? (unsigned long)(limit.rlim_cur - ZAPAS_PROCESOW_TORUS)
                                             : 0UL;

        if (potrzebne_stale >= bezpieczny_limit) {
            fprintf(stderr,
                    "Blad walidacji: zbyt niski limit procesow (RLIMIT_NPROC=%lu) "
                    "dla N=%d pociagow (potrzeba min. %lu + zapas %d).\n",
                    (unsigned long)limit.rlim_cur, cfg->liczba_pociagow,
                    potrzebne_stale, ZAPAS_PROCESOW_TORUS);
            return -1;
        }
    }
#endif

    return 0;
}

void wypisz_konfiguracje(const Konfiguracja *cfg) {
    if (cfg == NULL) {
        return;
    }

    const char *naglowek = cfg->uzyj_kolorow ? KOLOR_MAIN  : "";
    const char *reset    = cfg->uzyj_kolorow ? KOLOR_RESET : "";

    printf("%s==================================================%s\n", naglowek, reset);
    printf("%s  SYMULACJA METRA - KONFIGURACJA (TEMAT 11)       %s\n", naglowek, reset);
    printf("%s==================================================%s\n", naglowek, reset);
    printf("  Liczba pociagow (N):            %d\n", cfg->liczba_pociagow);
    printf("  Pojemnosc pociagu (P):          %d miejsc\n", cfg->pojemnosc_pociagu);
    printf("  Max liczba rowerow (R):         %d\n", cfg->max_rowerow);
    printf("  Czas postoju na stacji (T):     %d s\n", cfg->czas_postoju_s);
    printf("  Czas kursu kierunek A (Ti_A):   %d..%d s\n", cfg->czas_kursu_a_min, cfg->czas_kursu_a_max);
    printf("  Czas kursu kierunek B (Ti_B):   %d..%d s\n", cfg->czas_kursu_b_min, cfg->czas_kursu_b_max);

    if (cfg->liczba_pasazerow == 0) {
        printf("  Liczba pasazerow (M):           bez limitu (do zamkniecia stacji)\n");
    } else {
        printf("  Liczba pasazerow (M):           %d\n", cfg->liczba_pasazerow);
    }

    if (cfg->czas_symulacji_s == 0) {
        printf("  Limit czasu symulacji:          brak\n");
    } else {
        printf("  Limit czasu symulacji:          %d s\n", cfg->czas_symulacji_s);
    }

    printf("  Przyspieszenie czasu (-s):      %dx\n", cfg->skala_czasu);
    printf("  Plik logow:                     %s\n", cfg->plik_logow);

#ifdef RLIMIT_NPROC
    struct rlimit limit;
    if (getrlimit(RLIMIT_NPROC, &limit) == 0) {
        if (limit.rlim_cur == RLIM_INFINITY) {
            printf("  Limit procesow (RLIMIT_NPROC):  brak limitu\n");
        } else {
            printf("  Limit procesow (RLIMIT_NPROC):  %lu (maksymalny: %lu)\n",
                   (unsigned long)limit.rlim_cur, (unsigned long)limit.rlim_max);
        }
    }
#endif
    printf("%s==================================================%s\n", naglowek, reset);
}
