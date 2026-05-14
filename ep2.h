#ifndef EP2_H
#define EP2_H

#define _XOPEN_SOURCE 700

#include <pthread.h>

#define N_PISTAS 10
#define PISTA_REC 9
typedef struct Ciclista Ciclista;
typedef struct Equipe Equipe;

struct Ciclista {
    int equipe;
    char letra;
    int ativa;
    int pista;
    int posicao;
    int velocidade;
    int voltas;
    int precisa_revezar;
    int encerrar;
    int removeu_do_velodromo;
    long instante_chegada;
    pthread_t tid;
};

struct Equipe {
    Ciclista *a;
    Ciclista *b;
    int terminou;
    int removida;
    int voltas;
    int nova_volta;
    int voltas_vencidas;
    long instante_chegada;
    int desempate;
};

#endif
