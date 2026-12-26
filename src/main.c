/*
 * main.c - glowny program uruchamiajacy symulacje metra
 */

#include "common.h"
#include "config.h"
#include "ipc.h"
#include "logger.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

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

    // 4. Wypisujemy aktywna konfiguracje
    wypisz_konfiguracje(&cfg);

    // 5. Tworzymy klucz IPC oraz segment pamieci dzielonej (uprawnienia 0600)
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    if (klucz_shm == (key_t)-1) {
        return EXIT_FAILURE;
    }

    int shmid = -1;
    StanStacji *stan = NULL;
    if (shm_utworz(klucz_shm, &shmid, &stan) != 0) {
        return EXIT_FAILURE;
    }

    // 6. Tworzymy klucz IPC oraz zestaw semaforow (uprawnienia 0600)
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    if (klucz_sem == (key_t)-1) {
        shm_odlacz(stan);
        shm_usun(shmid);
        return EXIT_FAILURE;
    }

    int semid = sem_utworz(klucz_sem);
    if (semid == -1) {
        shm_odlacz(stan);
        shm_usun(shmid);
        return EXIT_FAILURE;
    }

    // Zapisujemy konfiguracje i nasz PID w pamieci dzielonej (pod ochrona semafora SEM_SHM)
    sem_opusc(semid, SEM_SHM);
    stan->cfg = cfg;
    stan->pid_main = getpid();
    sem_podnies(semid, SEM_SHM);

    // 7. Tworzymy unikalna nazwe potoku FIFO (z naszym UID i PID, zeby nie kolidowac na torusie)
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s_%u_%d",
             PREFIKS_FIFO_LOG, (unsigned int)getuid(), (int)getpid());

    sem_opusc(semid, SEM_SHM);
    snprintf(stan->sciezka_fifo, sizeof(stan->sciezka_fifo), "%s", sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // mkfifo() tworzy specjalny plik potoku nazwanego z uprawnieniami 0600
    if (mkfifo(sciezka_fifo, UPRAWNIENIA_PLIKU) == -1) {
        sem_usun(semid);
        shm_odlacz(stan);
        shm_usun(shmid);
        blad_krytyczny("main: mkfifo");
    }

    // 8. Uruchamiamy osobny proces ./bin/logger przez fork() + execv()
    pid_t pid_loggera = uruchom_loggera(sciezka_fifo, cfg.plik_logow, cfg.uzyj_kolorow);
    if (pid_loggera == -1) {
        unlink(sciezka_fifo); // sprzatamy plik FIFO z /tmp przed wyjsciem z bledem
        sem_usun(semid);
        shm_odlacz(stan);
        shm_usun(shmid);
        blad_krytyczny("main: fork(logger)");
    }

    sem_opusc(semid, SEM_SHM);
    stan->pid_logger = pid_loggera;
    sem_podnies(semid, SEM_SHM);

    // 9. Otwieramy nasz koniec FIFO do zapisu (budzi loggera czekajacego w O_RDONLY)
    if (logger_polacz(sciezka_fifo) != 0) {
        unlink(sciezka_fifo);
        waitpid(pid_loggera, NULL, 0); // odbieramy dziecko, zeby nie zostal zombie
        sem_usun(semid);
        shm_odlacz(stan);
        shm_usun(shmid);
        return EXIT_FAILURE;
    }

    // 10. Logujemy informacje o utworzonych zasobach IPC i testujemy komunikaty rol
    logger_wyslij(ROLA_MAIN,       "Utworzono IPC: SHM (shmid=%d, %zu B), SEM (semid=%d, %d semaforow), logger PID=%d.",
                  shmid, sizeof(StanStacji), semid, LICZBA_SEMAFOROW, (int)pid_loggera);
    logger_wyslij(ROLA_ZAWIADOWCA, "Zawiadowca: oglaszam kierunek A dla najblizszego pociagu.");
    logger_wyslij(ROLA_KASA,       "Kasa: stanowisko gotowe do sprzedazy biletow.");
    logger_wyslij(ROLA_MASZYNISTA, "Maszynista: pociag #1 czeka na wjazd na stacje (P=%d, R=%d).",
                  stan->cfg.pojemnosc_pociagu, stan->cfg.max_rowerow);
    logger_wyslij(ROLA_PASAZER,    "Pasazer: podchodze do kasy po bilet.");
    logger_wyslij(ROLA_VIP,        "VIP: wchodze na peron bez kolejki.");
    logger_wyslij(ROLA_MAIN,       "Koncze test i sprzatam wszystkie zasoby (FIFO + SHM + SEM).");

    // 11. Zamykamy nasz koniec FIFO -> read() w logger.c dostaje 0 (EOF) i konczy prace
    logger_rozlacz();

    // 12. Czekamy blokujaco na zakonczenie procesu loggera i odbieramy go (brak zombie)
    int status_dziecka = 0;
    while (waitpid(pid_loggera, &status_dziecka, 0) == -1) {
        if (errno == EINTR) {
            continue; // przerwal sygnal - czekamy dalej na dziecko
        }
        ostrzezenie_systemowe("main: waitpid(logger)");
        break;
    }

    // 13. Usuwamy plik potoku FIFO z /tmp oraz zasoby IPC z systemu (SEM + SHM)
    if (unlink(sciezka_fifo) == -1) {
        ostrzezenie_systemowe("main: unlink(FIFO)");
    }
    sem_usun(semid);
    shm_odlacz(stan);
    shm_usun(shmid);

    printf("\n[MAIN] Zakonczono prace. Logi zapisano w pliku: %s\n", cfg.plik_logow);
    return EXIT_SUCCESS;
}
