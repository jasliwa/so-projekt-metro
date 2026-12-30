/*
 * pasazer.c - osobny proces pojedynczego Pasazera na stacji metra
 *
 * Uruchamiany przez proces generatora za pomoca fork() + execv("./bin/pasazer", <nr_pasazera>).
 * Losuje swoje cechy (wiek, kierunek A/B, bagaz/rower, status VIP ~0.5% na kierunek),
 * a nastepnie kupuje/rejestruje bilet w Kasie przez kolejke komunikatow ('K').
 */

#include "common.h"
#include "config.h"
#include "ipc.h"
#include "logger.h"

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// Flaga ustawiana przy sygnale SIGINT (Ctrl+C) lub SIGTERM
static volatile sig_atomic_t otrzymano_stop = 0;

static void obsluga_stop(int numer_sygnalu) {
    otrzymano_stop = numer_sygnalu;
}

static void zainstaluj_sygnaly(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = obsluga_stop;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGINT, &sa, NULL) == -1) {
        ostrzezenie_systemowe("pasazer: sigaction(SIGINT)");
    }
    if (sigaction(SIGTERM, &sa, NULL) == -1) {
        ostrzezenie_systemowe("pasazer: sigaction(SIGTERM)");
    }
}

int main(int argc, char *argv[]) {
    // Odczytujemy numer pasazera (#1, #2, ...) przekazany przez generator w argv[1]
    int nr_pasazera = 1;
    if (argc >= 2) {
        nr_pasazera = (int)strtol(argv[1], NULL, 10);
    }

    zainstaluj_sygnaly();

    // Inicjalizujemy losowanie czasem + PID procesu (samo time() zmienia sie raz na sekunde,
    // wiec bez getpid() wszyscy pasazerowie powstali w tej samej sekundzie wylosowaliby to samo)
    srand((unsigned int)time(NULL) + (unsigned int)getpid());

    // 1. Wyliczamy te same klucze IPC ('M', 'S', 'K', 'T') co proces main
    key_t klucz_shm = utworz_klucz_ipc(ID_PAMIEC_DZIELONA);
    key_t klucz_sem = utworz_klucz_ipc(ID_SEMAFORY);
    key_t klucz_kasa = utworz_klucz_ipc(ID_KOLEJKA_KASA);
    key_t klucz_pociag = utworz_klucz_ipc(ID_KOLEJKA_POCIAG);
    if (klucz_shm == (key_t)-1 || klucz_sem == (key_t)-1 ||
        klucz_kasa == (key_t)-1 || klucz_pociag == (key_t)-1) {
        return EXIT_FAILURE;
    }

    // 2. Dolaczamy sie do istniejacej pamieci dzielonej, semaforow i obu kolejek MSG
    int shmid = -1;
    StanStacji *stan = NULL;
    if (shm_dolacz(klucz_shm, &shmid, &stan) != 0) {
        return EXIT_FAILURE;
    }

    int semid = sem_dolacz(klucz_sem);
    int msgid_kasa = msg_dolacz(klucz_kasa);
    int msgid_pociag = msg_dolacz(klucz_pociag);
    if (semid == -1 || msgid_kasa == -1 || msgid_pociag == -1) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 3. Odczytujemy konfiguracje i sciezke do FIFO loggera z pamieci dzielonej
    Konfiguracja cfg;
    char sciezka_fifo[MAX_DLUGOSC_SCIEZKI];
    sem_opusc(semid, SEM_SHM);
    cfg = stan->cfg;
    snprintf(sciezka_fifo, sizeof(sciezka_fifo), "%s", stan->sciezka_fifo);
    sem_podnies(semid, SEM_SHM);

    // 4. Laczymy sie do FIFO loggera
    if (logger_polacz(sciezka_fifo) != 0) {
        shm_odlacz(stan);
        return EXIT_FAILURE;
    }

    // 5. Losujemy cechy pasazera zgodne z trescia tematu:
    //    - wiek (18..80 lat; dzieci < 8 lat jako watek pthread dojda później
    //    - kierunek A lub B (po 50%)
    //    - rower (ok. 25%, jesli pociagi maja miejsca na rowery R > 0)
    //    - status VIP (ok. 0.5% na kazdy kierunek, czyli 1 na 200 osob)
    int wiek = 18 + (rand() % 63);
    Kierunek kierunek = KIERUNEK_A;
    if (rand() % 2 == 1) {
        kierunek = KIERUNEK_B;
    }

    bool ma_rower = false;
    if (cfg.max_rowerow > 0 && (rand() % 4 == 0)) {
        ma_rower = true;
    }

    bool czy_vip = false;
    if (rand() % 200 == 0) {
        czy_vip = true;
    }

    RolaProcesu moja_rola = ROLA_PASAZER;
    const char *etykieta_osoby = "Pasazer";
    if (czy_vip) {
        moja_rola = ROLA_VIP; // VIP wyswietla sie na zolto pogrubionym kolorem
        etykieta_osoby = "VIP";
    }

    const char *bagaz_tekst = "bagaz";
    if (ma_rower) {
        bagaz_tekst = "rower";
    }

    // 6. Wysylamy prosbe o bilet / rejestracje do Kasy przez kolejke MSG ('K')
    KomunikatKasa prosba;
    memset(&prosba, 0, sizeof(prosba));
    if (czy_vip) {
        prosba.mtype = MSG_TYP_VIP; // mtype=1 -> Kasa obsluzy przed zwyklymi pasazerami!
    } else {
        prosba.mtype = MSG_TYP_ZWYKLY; // mtype=2
    }
    prosba.pid_pasazera = getpid();
    prosba.kierunek = kierunek;
    prosba.czy_vip = czy_vip;
    prosba.ma_rower = ma_rower;
    prosba.ma_dziecko = false;

    if (otrzymano_stop == 0 && msg_wyslij(msgid_kasa, &prosba, sizeof(prosba)) == 0) {
        // Czekamy w uspieniu (0% CPU) na odpowiedz Kasy z etykieta rowna naszemu PID!
        KomunikatKasa odpowiedz;
        memset(&odpowiedz, 0, sizeof(odpowiedz));
        int wynik = msg_odbierz(msgid_kasa, &odpowiedz, sizeof(odpowiedz), (long)getpid());

        if (wynik == 0) {
            if (odpowiedz.bilet_wazny) {
                logger_wyslij(moja_rola, "%s #%d (wiek=%d, kier=%s, %s): otrzymalem bilet #%d.",
                              etykieta_osoby, nr_pasazera, wiek,
                              kierunek_na_tekst(kierunek), bagaz_tekst, odpowiedz.nr_biletu);
            } else {
                logger_wyslij(moja_rola, "%s #%d: Kasa odmowila biletu (stacja zamknieta) - odchodze.",
                              etykieta_osoby, nr_pasazera);
            }
        }
    }

    // 7. Pasazer TYLKO sie odlacza (zasoby usuwa wylacznie main)
    logger_rozlacz();
    shm_odlacz(stan);
    return EXIT_SUCCESS;
}
