/*
 * logger.c - osobny proces zbierajacy logi przez potok FIFO
 *
 * Uruchamiany przez main za pomoca fork() + execv():
 *   ./bin/logger <sciezka_fifo> <plik_logow> <uzyj_kolorow: 1 lub 0>
 *
 * Zadania procesu logger:
 *   1. Otwiera plik raportu symulacji przez open() z uprawnieniami 0600.
 *   2. Otwiera potok nazwany FIFO do odczytu (blokuje sie, nie obciaza CPU).
 *   3. Kazda odebrana paczke WiadomoscLog:
 *        - zapisuje jako czysty tekst (bez kolorow) do pliku przez write(),
 *        - wyswietla na ekranie z kolorem przypisanym do roli procesu.
 *   4. Gdy wszyscy nadawcy zamkna FIFO, read() zwraca 0 -> logger zamyka pliki i konczy.
 */

#include "common.h"
#include "logger.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// Zwraca krotka nazwe roli wyswietlana w nawiasach [ ... ]
static const char *nazwa_roli(RolaProcesu rola) {
    switch (rola) {
        case ROLA_MAIN:        return "MAIN";
        case ROLA_ZAWIADOWCA:  return "ZAWIADOWCA";
        case ROLA_KASA:        return "KASA";
        case ROLA_MASZYNISTA:  return "MASZYNISTA";
        case ROLA_PASAZER:     return "PASAZER";
        case ROLA_VIP:         return "VIP";
        case ROLA_OSTRZEZENIE: return "OSTRZEZENIE";
        case ROLA_BLAD:        return "BLAD";
        default:               return "INNY";
    }
}

// Zwraca kod koloru ANSI dla danej roli procesu
static const char *kolor_roli(RolaProcesu rola) {
    switch (rola) {
        case ROLA_MAIN:        return KOLOR_MAIN;
        case ROLA_ZAWIADOWCA:  return KOLOR_ZAWIADOWCA;
        case ROLA_KASA:        return KOLOR_KASA;
        case ROLA_MASZYNISTA:  return KOLOR_MASZYNISTA;
        case ROLA_PASAZER:     return KOLOR_PASAZER;
        case ROLA_VIP:         return KOLOR_VIP;
        case ROLA_OSTRZEZENIE: return KOLOR_OSTRZEZENIE;
        case ROLA_BLAD:        return KOLOR_BLAD;
        default:               return KOLOR_RESET;
    }
}

// Zapisuje caly bufor tekstu do pliku przez write() (odporne na EINTR i czesciowy zapis)
static int zapisz_calosc(int fd, const char *bufor, size_t dlugosc) {
    size_t zapisano_lacznie = 0; // ile bajtow udalo sie juz zapisac na dysk

    while (zapisano_lacznie < dlugosc) { // powtarzamy, dopoki nie zapiszemy calej linijki
        // Zapisujemy od miejsca gdzie skonczylismy (bufor + zapisano_lacznie) tyle ile zostalo
        ssize_t n = write(fd, bufor + zapisano_lacznie, dlugosc - zapisano_lacznie);
        if (n == -1) {
            if (errno == EINTR) {
                continue; // przerwal sygnal - probujemy dopisac reszte
            }
            ostrzezenie_systemowe("logger: write(plik_logow)");
            return -1;
        }
        zapisano_lacznie += (size_t)n; // dodajemy liczbe zapisanych teraz bajtow
    }
    return 0;
}

// Odczytuje dokladnie jedna paczke WiadomoscLog z potoku FIFO
// Zwraca: 1 = odczytano paczke, 0 = koniec potoku (wszyscy zamkneli), -1 = blad
static int czytaj_paczke(int fd_fifo, WiadomoscLog *paczka) {
    // Rzutujemy wskaznik na char*, zeby moc przesuwac sie po pojedynczych bajtach
    char *bufor = (char *)paczka;
    size_t odczytano_lacznie = 0; // ile bajtow juz wpadlo z FIFO
    size_t oczekiwano = sizeof(*paczka); // czekamy na pelne 264 bajty struktury

    while (odczytano_lacznie < oczekiwano) {
        // read() czeka blokujaco (0% CPU), az ktos wrzuci dane do FIFO
        ssize_t n = read(fd_fifo, bufor + odczytano_lacznie, oczekiwano - odczytano_lacznie);
        if (n == -1) {
            if (errno == EINTR) {
                continue; // przerwal sygnal - wznawiamy czytanie
            }
            ostrzezenie_systemowe("logger: read(FIFO)");
            return -1;
        }
        if (n == 0) {
            // Wszyscy pisarze zamkneli swoj koniec FIFO -> sygnal konca pracy loggera
            return 0;
        }
        odczytano_lacznie += (size_t)n; // dodajemy liczbe odebranych bajtow
    }
    return 1; // odebrano pelna paczke!
}

int main(int argc, char *argv[]) {
    if (argc < 4) { // sprawdzamy, czy main.c przekazal wszystkie 3 parametry
        fprintf(stderr, "Uzycie wewnetrzne: %s <sciezka_fifo> <plik_logow> <kolory: 1|0>\n", argv[0]);
        return EXIT_FAILURE;
    }

    // Logger ignoruje Ctrl+C (SIGINT), zeby zdazyl odebrac i zapisac ostatnie logi sprzatania.
    // Sam zakonczy prace czysto, gdy wszyscy nadawcy zamkna FIFO (read() zwroci wtedy 0).
    struct sigaction sa_ign;
    memset(&sa_ign, 0, sizeof(sa_ign));
    sa_ign.sa_handler = SIG_IGN;
    sigemptyset(&sa_ign.sa_mask);
    sa_ign.sa_flags = 0;
    if (sigaction(SIGINT, &sa_ign, NULL) == -1) {
        ostrzezenie_systemowe("logger: sigaction(SIGINT)");
    }

    const char *sciezka_fifo = argv[1]; // sciezka do potoku FIFO
    const char *plik_logow = argv[2]; // sciezka pliku raportu (np. logs/metro.log)
    bool uzyj_kolorow = (strcmp(argv[3], "1") == 0); // strcmp==0 oznacza, ze napisy sa rowne

    // 1. Tworzymy/zerujemy plik raportu symulacji (zapis | utworz | wyczysc) z uprawnieniami 0600
    int fd_plik = open(plik_logow, O_WRONLY | O_CREAT | O_TRUNC, UPRAWNIENIA_PLIKU);
    if (fd_plik == -1) {
        blad_krytyczny("logger: open(plik_logow)");
    }

    // 2. Otwieramy FIFO tylko do odczytu (czeka blokujaco, az main otworzy je do zapisu)
    int fd_fifo = -1;
    while ((fd_fifo = open(sciezka_fifo, O_RDONLY)) == -1) {
        if (errno == EINTR) {
            continue; // przerwal sygnal - probujemy otworzyc ponownie
        }
        close(fd_plik); // przed wyjsciem z bledem zamykamy otwarty wczesniej plik logow
        blad_krytyczny("logger: open(FIFO do odczytu)");
    }

    // 3. Glowna petla: odbieramy kolejne paczki z FIFO, dopoki czytaj_paczke() zwraca 1
    WiadomoscLog paczka;
    int status;
    while ((status = czytaj_paczke(fd_fifo, &paczka)) == 1) {
        // Dla bezpieczenstwa upewniamy sie, ze napis konczy sie znakiem '\0'
        paczka.tresc[MAX_TRESC_LOGU - 1] = '\0';

        // Pobieramy aktualna godzine i formatujemy jako "HH:MM:SS"
        time_t teraz = time(NULL); // liczba sekund od 1970 r.
        struct tm czas_lokalny; // struktura z godzina, minuta i sekunda
        char znacznik_czasu[16];
        if (localtime_r(&teraz, &czas_lokalny) != NULL) {
            strftime(znacznik_czasu, sizeof(znacznik_czasu), "%H:%M:%S", &czas_lokalny);
        } else {
            snprintf(znacznik_czasu, sizeof(znacznik_czasu), "00:00:00");
        }

        const char *etykieta = nazwa_roli(paczka.rola); // zamieniamy enum na tekst (np. "KASA")

        // Skladamy czysta linijke do pliku (minusy %-11s i %-6d wyrownuja kolumny w lewo)
        char linia_plik[384];
        int dlugosc = snprintf(linia_plik, sizeof(linia_plik),
                               "[%s] [%-11s] [PID:%-6d] %s\n",
                               znacznik_czasu, etykieta, (int)paczka.pid, paczka.tresc);

        if (dlugosc > 0) {
            size_t do_zapisu = (size_t)dlugosc;
            if (do_zapisu >= sizeof(linia_plik)) {
                do_zapisu = sizeof(linia_plik) - 1; // nie przekraczamy rozmiaru tablicy linia_plik
            }
            zapisz_calosc(fd_plik, linia_plik, do_zapisu); // zapisujemy czysta linijke na dysk
        }

        // Wyswietlamy te sama linijke w terminalu (z kolorem roli lub bez)
        if (uzyj_kolorow) {
            printf("%s%s%s", kolor_roli(paczka.rola), linia_plik, KOLOR_RESET);
        } else {
            printf("%s", linia_plik);
        }
        fflush(stdout); // natychmiastowe wypchniecie tekstu na ekran
    }

    // 4. Zamykamy oba deskryptory przed zakonczeniem procesu loggera
    if (close(fd_fifo) == -1) {
        ostrzezenie_systemowe("logger: close(FIFO)");
    }
    if (close(fd_plik) == -1) {
        ostrzezenie_systemowe("logger: close(plik_logow)");
    }

    if (status < 0) {
        return EXIT_FAILURE; // wyjscie z bledem, jesli read() zawiodl
    }
    return EXIT_SUCCESS; // czyste zakonczenie (status == 0)
}
