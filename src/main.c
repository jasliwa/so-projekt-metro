/*
 * main.c - glowny program uruchamiajacy symulacje metra
 */

#include "common.h"
#include "config.h"
#include "ipc.h"
#include "logger.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

// Flaga ustawiana przez obsluge sygnalu (SIGINT po Ctrl+C lub SIGTERM z polecenia kill).
// Typ volatile sig_atomic_t gwarantuje bezpieczny zapis i odczyt podczas przerwania sygnalem.
static volatile sig_atomic_t przerwano_sygnalem = 0;

// Struktura zbierajaca wszystkie zasoby utworzone przez main, zeby latwo je posprzatac w jednym miejscu
typedef struct {
    int shmid;
    StanStacji *stan;
    int semid;
    int msgid_kasa;
    int msgid_pociag;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    bool fifo_utworzone;
    bool logger_polaczony;
    pid_t pid_loggera;
} ZasobyMain;

// Funkcja wywolywana automatycznie przez Linux po nacisnieciu Ctrl+C (SIGINT) lub SIGTERM.
// Wewnatrz obslugi sygnalu NIE wolno wywolywac printf ani IPC - ustawiamy tylko prosta flage
static void obsluga_sygnalu_konca(int numer_sygnalu) {
    przerwano_sygnalem = numer_sygnalu;
}

// Rejestruje nasza obsluge dla SIGINT (Ctrl+C) oraz SIGTERM (kill) za pomoca sigaction()
static int zainstaluj_obsluge_sygnalow(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_sygnalu_konca; // funkcja, ktora uruchomi sie po nadejsciu sygnalu
    sigemptyset(&sa.sa_mask); // podczas obslugi nie blokujemy dodatkowych sygnalow
    sa.sa_flags = 0; // brak SA_RESTART - przerwane czekanie od razu odda sterowanie

    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("main: sigaction(SIGINT)");
        return -1;
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("main: sigaction(SIGTERM)");
        return -1;
    }
    return 0;
}

// Sprzata w bezpiecznej kolejnosci wszystkie zasoby, ktore zdazyly powstac
// (FIFO, proces loggera bez zombie, kolejki MSG, semafory SEM i pamiec dzielona SHM)
static void posprzataj_zasoby(ZasobyMain *z) {
    // 1. Zamykamy nasz koniec FIFO -> read() w logger.c dostaje 0 (EOF) i logger sam konczy prace
    if (z->logger_polaczony) {
        logger_rozlacz();
        z->logger_polaczony = false;
    } else if (z->pid_loggera > 0) {
        // Jesli nie zdazylismy otworzyc FIFO, przerywamy loggera przez SIGTERM, zeby nie czekal wiecznie
        kill(z->pid_loggera, SIGTERM);
    }

    // 2. Odbieramy proces loggera przez waitpid(), zeby nie zostal zaden proces zombie
    if (z->pid_loggera > 0) {
        int status_dziecka = 0;
        while (waitpid(z->pid_loggera, &status_dziecka, 0) == -1) {
            if (errno == EINTR) {
                continue; // przerwal sygnal - czekamy dalej na dziecko
            }
            ostrzezenie_systemowe("main: waitpid(logger)");
            break;
        }
        z->pid_loggera = -1;
    }

    // 3. Usuwamy plik potoku FIFO z katalogu /tmp
    if (z->fifo_utworzone) {
        if (unlink(z->sciezka_fifo) == -1) {
            ostrzezenie_systemowe("main: unlink(FIFO)");
        }
        z->fifo_utworzone = false;
    }

    // 4. Usuwamy zasoby IPC z systemu Linux (kazda funkcja sama ignoruje -1 lub NULL)
    msg_usun(z->msgid_pociag);
    z->msgid_pociag = -1;

    msg_usun(z->msgid_kasa);
    z->msgid_kasa = -1;

    sem_usun(z->semid);
    z->semid = -1;

    shm_odlacz(z->stan);
    z->stan = NULL;

    shm_usun(z->shmid);
    z->shmid = -1;
}

// Uruchamia osobny proces loggera przez fork() + execv() i zwraca jego PID (lub -1 przy bledzie)
static pid_t uruchom_loggera(char *sciezka_fifo, char *plik_logow, bool uzyj_kolorow) {
    pid_t pid = fork(); // klonujemy proces main: w dziecku pid==0, w rodzicu pid==PID dziecka
    if (pid == -1) {
        return -1; // nie udalo sie utworzyc nowego procesu
    }

    if (pid == 0) {
        // Ten blok wykonuje WYLACZNIE proces potomny (dziecko)
        char program[] = "./bin/logger";
        // execv() przekazuje tylko napisy, wiec zamieniamy bool na tekst "1" lub "0"
        char tryb_koloru[2];
        if (uzyj_kolorow) {
            tryb_koloru[0] = '1';
        } else {
            tryb_koloru[0] = '0';
        }
        tryb_koloru[1] = '\0'; // znak konca napisu

        // Tablica argv[] dla procesu logger.c (musi konczyc sie NULL!)
        char *argumenty[] = {
            program,      // argv[0]
            sciezka_fifo, // argv[1]
            plik_logow,   // argv[2]
            tryb_koloru,  // argv[3]
            NULL          // koniec listy argumentow dla execv()
        };

        execv(program, argumenty); // podmienia kod dziecka na program ./bin/logger
        // Tutaj program dojdzie TYLKO jesli execv() zawiodlo (np. brak pliku ./bin/logger)
        blad_krytyczny("main: execv(./bin/logger)");
    }

    // Ten wiersz wykonuje WYLACZNIE rodzic - zwracamy PID uruchomionego loggera
    return pid;
}

int main(int argc, char *argv[]) {
    Konfiguracja cfg;

    // 1. Wpisujemy bezpieczne wartosci domyslne
    ustaw_domyslna_konfiguracje(&cfg);

    // 2. Nadpisujemy je tym, co uzytkownik podal w terminalu (np. -n 4 -p 12)
    int wynik_argumentow = wczytaj_argumenty(argc, argv, &cfg);
    if (wynik_argumentow == 1) {
        // Uzytkownik wpisal -h (pomoc) - konczymy normalnie
        return EXIT_SUCCESS;
    }
    if (wynik_argumentow < 0) {
        return EXIT_FAILURE;
    }

    // 3. Sprawdzamy, czy podane liczby maja sens i czy miescimy sie w limicie procesow
    if (sprawdz_konfiguracje(&cfg) != 0) {
        return EXIT_FAILURE;
    }

    // 4. Wypisujemy aktywna konfiguracje i rejestrujemy obsluge sygnalow Ctrl+C / SIGTERM
    wypisz_konfiguracje(&cfg);
    if (zainstaluj_obsluge_sygnalow() != 0) {
        return EXIT_FAILURE;
    }

    // Inicjalizujemy strukture zasobow bezpiecznymi wartosciami (-1 / NULL / false)
    ZasobyMain zasoby;
    memset(&zasoby, 0, sizeof(zasoby));
    zasoby.shmid = -1;
    zasoby.stan = NULL;
    zasoby.semid = -1;
    zasoby.msgid_kasa = -1;
    zasoby.msgid_pociag = -1;
    zasoby.pid_loggera = -1;

    // 5. Tworzymy klucz IPC oraz segment pamieci dzielonej (uprawnienia 0600)
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    if (klucz_shm == (key_t)-1) {
        return EXIT_FAILURE;
    }

    if (shm_utworz(klucz_shm, &zasoby.shmid, &zasoby.stan) != 0) {
        return EXIT_FAILURE;
    }

    // 6. Tworzymy klucz IPC oraz zestaw semaforow (uprawnienia 0600)
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    if (klucz_sem == (key_t)-1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.semid = sem_utworz(klucz_sem);
    if (zasoby.semid == -1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    // 7. Tworzymy dwie kolejki komunikatow: dla Kasy ('K') i dla Pociagu ('T'), uprawnienia 0600
    key_t klucz_kasa = utworz_klucz_ipc(ID_KOLEJKA_KASA);
    key_t klucz_pociag = utworz_klucz_ipc(ID_KOLEJKA_POCIAG);
    if (klucz_kasa == (key_t)-1 || klucz_pociag == (key_t)-1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.msgid_kasa = msg_utworz(klucz_kasa);
    if (zasoby.msgid_kasa == -1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    zasoby.msgid_pociag = msg_utworz(klucz_pociag);
    if (zasoby.msgid_pociag == -1) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    // Zapisujemy konfiguracje i nasz PID w pamieci dzielonej (pod ochrona semafora SEM_SHM)
    sem_opusc(zasoby.semid, SEM_SHM);
    zasoby.stan->cfg = cfg;
    zasoby.stan->pid_main = getpid();
    sem_podnies(zasoby.semid, SEM_SHM);

    // 8. Tworzymy unikalna nazwe potoku FIFO (z naszym UID i PID, zeby nie kolidowac na torusie)
    snprintf(zasoby.sciezka_fifo, sizeof(zasoby.sciezka_fifo), "%s_%u_%d",
             PREFIKS_FIFO_LOG, (unsigned int)getuid(), (int)getpid());

    sem_opusc(zasoby.semid, SEM_SHM);
    snprintf(zasoby.stan->sciezka_fifo, sizeof(zasoby.stan->sciezka_fifo), "%s", zasoby.sciezka_fifo);
    sem_podnies(zasoby.semid, SEM_SHM);

    // mkfifo() tworzy specjalny plik potoku nazwanego z uprawnieniami 0600
    if (mkfifo(zasoby.sciezka_fifo, UPRAWNIENIA_PLIKU) == -1) {
        ostrzezenie_systemowe("main: mkfifo");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }
    zasoby.fifo_utworzone = true;

    // 9. Uruchamiamy osobny proces ./bin/logger przez fork() + execv()
    zasoby.pid_loggera = uruchom_loggera(zasoby.sciezka_fifo, cfg.plik_logow, cfg.uzyj_kolorow);
    if (zasoby.pid_loggera == -1) {
        ostrzezenie_systemowe("main: fork(logger)");
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }

    sem_opusc(zasoby.semid, SEM_SHM);
    zasoby.stan->pid_logger = zasoby.pid_loggera;
    sem_podnies(zasoby.semid, SEM_SHM);

    // 10. Otwieramy nasz koniec FIFO do zapisu (budzi loggera czekajacego w O_RDONLY)
    if (logger_polacz(zasoby.sciezka_fifo) != 0) {
        posprzataj_zasoby(&zasoby);
        return EXIT_FAILURE;
    }
    zasoby.logger_polaczony = true;

    // 11. Logujemy utworzone zasoby IPC i robimy krotki test wysylania/odbioru w kolejce Kasy
    logger_wyslij(ROLA_MAIN, "Utworzono IPC: SHM=%d (%zu B), SEM=%d (%d sem.), MSG_KASA=%d, MSG_POCIAG=%d.",
                  zasoby.shmid, sizeof(StanStacji), zasoby.semid, LICZBA_SEMAFOROW,
                  zasoby.msgid_kasa, zasoby.msgid_pociag);

    // Test kolejki Kasy: wysylamy jedna paczke testowa i od razu ja odbieramy przez msgrcv()
    KomunikatKasa test_wysylka;
    memset(&test_wysylka, 0, sizeof(test_wysylka));
    test_wysylka.mtype = MSG_TYP_VIP;
    test_wysylka.pid_pasazera = getpid();
    test_wysylka.kierunek = KIERUNEK_A;
    test_wysylka.czy_vip = true;

    if (msg_wyslij(zasoby.msgid_kasa, &test_wysylka, sizeof(test_wysylka)) == 0) {
        KomunikatKasa test_odbior;
        memset(&test_odbior, 0, sizeof(test_odbior));
        // Odbieramy z typem -2 (najpierw VIP=1, potem zwykly=2)
        if (msg_odbierz(zasoby.msgid_kasa, &test_odbior, sizeof(test_odbior), MSG_TYP_ODBIERZ_ZADANIE) == 0) {
            logger_wyslij(ROLA_KASA, "Test MSG OK: odebrano prosbe (mtype=%ld, PID=%d, kierunek=%s).",
                          test_odbior.mtype, (int)test_odbior.pid_pasazera,
                          kierunek_na_tekst(test_odbior.kierunek));
        }
    }

    // Jesli podano -d <sekundy>, czekamy (mozna wtedy sprawdzic ipcs i przetestowac Ctrl+C)
    if (cfg.czas_symulacji_s > 0) {
        logger_wyslij(ROLA_MAIN, "Czekam %d s (nacisnij Ctrl+C, aby przetestowac bezpieczne sprzatanie)...",
                      cfg.czas_symulacji_s);
        int kroki = cfg.czas_symulacji_s * 10; // kazdy krok to 100 ms (0.1 s), bez obciazania CPU
        for (int i = 0; i < kroki; i++) {
            if (przerwano_sygnalem != 0) {
                break; // natychmiast przerywamy czekanie po Ctrl+C lub SIGTERM
            }
            czekaj_ms(100);
        }
    }

    if (przerwano_sygnalem != 0) {
        logger_wyslij(ROLA_OSTRZEZENIE, "Otrzymano sygnal %d - koncze awaryjnie i sprzatam wszystkie zasoby.",
                      (int)przerwano_sygnalem);
    } else {
        logger_wyslij(ROLA_MAIN, "Koncze test i sprzatam wszystkie zasoby (FIFO + SHM + SEM + MSG).");
    }

    // 12. Jedno wspolne sprzatanie (zamyka FIFO, odbiera loggera przez waitpid, usuwa FIFO i IPC)
    posprzataj_zasoby(&zasoby);

    printf("\n[MAIN] Zakonczono prace. Logi zapisano w pliku: %s\n", cfg.plik_logow);
    return EXIT_SUCCESS;
}
