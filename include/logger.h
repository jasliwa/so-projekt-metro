/*
 * logger.h - obsluga wspolnego procesu loggera (potok nazwany FIFO)
 *
 * Kazdy proces symulacji (main, kasa, maszynista, zawiadowca, pasazer)
 * wysyla swoje komunikaty przez FIFO do jednego procesu loggera.
 * Dzieki temu linie z roznych procesow nigdy sie ze soba nie mieszaja.
 */

#ifndef METRO_LOGGER_H
#define METRO_LOGGER_H

#include <sys/types.h>

// Maksymalna dlugosc pojedynczej wiadomosci tekstowej w logu
#define MAX_TRESC_LOGU 256

// Rola procesu wysylajacego komunikat (decyduje o nazwie i kolorze w terminalu)
typedef enum {
    ROLA_MAIN = 0,
    ROLA_ZAWIADOWCA,
    ROLA_KASA,
    ROLA_MASZYNISTA,
    ROLA_PASAZER,
    ROLA_VIP,
    ROLA_OSTRZEZENIE,
    ROLA_BLAD
} RolaProcesu;

// Paczka danych wysylana przez potok nazwany FIFO do procesu loggera.
// Jej rozmiar (~264 bajty) jest duzo mniejszy niz PIPE_BUF (4096 bajtow),
// wiec system Linux gwarantuje, ze cala paczka dotrze w jednym kawalku.
typedef struct {
    RolaProcesu rola;
    pid_t       pid;
    char        tresc[MAX_TRESC_LOGU];
} WiadomoscLog;

/* --- Funkcje dla procesow wysylajacych logi (napisane w src/logger_klient.c) --- */

// Otwiera potok FIFO do zapisu (wywolujemy raz na poczatku procesu)
// Zwraca 0 gdy sie udalo, -1 przy bledzie
int logger_polacz(const char *sciezka_fifo);

// Wysyla sformatowany komunikat do loggera (dziala jak printf)
// Zwraca 0 gdy sie udalo, -1 przy bledzie
int logger_wyslij(RolaProcesu rola, const char *format, ...);

// Zamyka potok FIFO (wywolujemy przed zakonczeniem procesu)
void logger_rozlacz(void);

#endif