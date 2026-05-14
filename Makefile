CC = gcc
CFLAGS = -Wall -Wextra -pedantic -std=c11 -pthread

all: ep2

ep2: ep2.c ep2.h
	$(CC) $(CFLAGS) ep2.c -o ep2

clean:
	rm -f ep2 *.o
