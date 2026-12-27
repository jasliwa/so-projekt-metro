# Makefile - automatyczna kompilacja projektu Metro (Temat 11)

CC     = gcc
CFLAGS = -std=c11 -D_DEFAULT_SOURCE -D_POSIX_C_SOURCE=200809L \
         -Wall -Wextra -Werror -pedantic -g -pthread -Iinclude

# Informuje make, ze 'all' i 'clean' to polecenia, a nie nazwy plikow
.PHONY: all clean

# Domyslny cel - buduje wszystkie programy projektu
all: bin/main bin/logger bin/zawiadowca bin/kasa

# Program glowny
bin/main: src/main.c src/utils.c src/logger_klient.c src/ipc.c include/common.h include/config.h include/logger.h include/ipc.h
	mkdir -p bin logs
	$(CC) $(CFLAGS) src/main.c src/utils.c src/logger_klient.c src/ipc.c -o bin/main

# Osobny proces loggera (odbiera komunikaty przez FIFO i zapisuje do pliku)
bin/logger: src/logger.c src/utils.c include/common.h include/config.h include/logger.h
	mkdir -p bin logs
	$(CC) $(CFLAGS) src/logger.c src/utils.c -o bin/logger

# Osobny proces Zawiadowcy (oglasza kierunki A/B i wysyla sygnaly stacji)
bin/zawiadowca: src/zawiadowca.c src/utils.c src/logger_klient.c src/ipc.c include/common.h include/config.h include/logger.h include/ipc.h
	mkdir -p bin logs
	$(CC) $(CFLAGS) src/zawiadowca.c src/utils.c src/logger_klient.c src/ipc.c -o bin/zawiadowca

# Osobny proces Kasy (sprzedaje bilety i rejestruje wchodzacych pasazerow)
bin/kasa: src/kasa.c src/utils.c src/logger_klient.c src/ipc.c include/common.h include/config.h include/logger.h include/ipc.h
	mkdir -p bin logs
	$(CC) $(CFLAGS) src/kasa.c src/utils.c src/logger_klient.c src/ipc.c -o bin/kasa

# Czyszczenie plikow wynikowych i logow
clean:
	rm -rf bin logs/*.log
