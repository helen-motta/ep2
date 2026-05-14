#define _XOPEN_SOURCE 700
#include "ep2.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int n, d, k;
static int eh_eficiente = 0;
static int eh_debug = 0;
static long tempo_global = 0;
static int equipes_finalizadas = 0;

static int passo_atual = 0;
static int concluidas_no_passo = 0;

static Ciclista ***velodromo;
static Equipe *equipes;

static pthread_mutex_t mutex_global = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t *mutex_metro = NULL;
static pthread_mutex_t mutex_equipes = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t mutex_sync = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond_novo_passo = PTHREAD_COND_INITIALIZER;
static pthread_cond_t cond_passo_pronto = PTHREAD_COND_INITIALIZER;

static int threads_vivas = 0;

// Trava o mutex da coluna no modo eficiente ou o mutex global no modo ingenuo
static void lock_metro(int metro) {
  if (eh_eficiente)
    pthread_mutex_lock(&mutex_metro[metro]);
  else
    pthread_mutex_lock(&mutex_global);
}

// libera o mutex da coluna no modo eficiente ou o mutex global no modo ingenuo
static void unlock_metro(int metro) {
  if (eh_eficiente)
    pthread_mutex_unlock(&mutex_metro[metro]);
  else
    pthread_mutex_unlock(&mutex_global);
}

// Trava as duas colunas envolvidas no movimento em ordem fixa
static void lock_dois_metros(int a, int b) {
  if (!eh_eficiente) {
    pthread_mutex_lock(&mutex_global);
    return;
  }

  if (a > b) {
    int aux = a;
    a = b;
    b = aux;
  }

  pthread_mutex_lock(&mutex_metro[a]);
  if (a != b)
    pthread_mutex_lock(&mutex_metro[b]);
}

// Libera as duas colunas envolvidas no movimento
static void unlock_dois_metros(int a, int b) {
  if (!eh_eficiente) {
    pthread_mutex_unlock(&mutex_global);
    return;
  }

  if (a > b) {
    int aux = a;
    a = b;
    b = aux;
  }

  if (a != b)
    pthread_mutex_unlock(&mutex_metro[b]);
  pthread_mutex_unlock(&mutex_metro[a]);
}

// intervalo em milissegundos para cada velocidade
static int intervalo_ms_por_metro(int velocidade) {
  if (velocidade == 60)
    return 60;
  if (velocidade == 30)
    return 120;
  return 240;
}

// define a velocidade da proxima volta da ciclista
static int sorteia_velocidade(Ciclista *ciclista, int anterior) {
  (void)ciclista;
  int r = (int)(rand() % 100);

  if (anterior == 30)
    return (r < 80) ? 60 : 30;

  return (r < 40) ? 60 : 30;
}

// remove ciclista da matriz do velodromo
static void remove_do_velodromo(Ciclista *ciclista) {
  if (ciclista->removeu_do_velodromo)
    return;

  lock_metro(ciclista->posicao);
  if (velodromo[ciclista->posicao][ciclista->pista] == ciclista)
    velodromo[ciclista->posicao][ciclista->pista] = NULL;
  ciclista->removeu_do_velodromo = 1;
  unlock_metro(ciclista->posicao);
}

// faz o revezamento
static void tentar_revezamento(Ciclista *ciclista) {
  if (!ciclista->ativa || !ciclista->precisa_revezar)
    return;

  Equipe *equipe = &equipes[ciclista->equipe - 1];
  Ciclista *outra_ciclista = (equipe->a == ciclista) ? equipe->b : equipe->a;

  lock_metro(ciclista->posicao);

  if (!outra_ciclista->encerrar &&
      outra_ciclista->posicao == ciclista->posicao &&
      outra_ciclista->pista == PISTA_REC &&
      velodromo[ciclista->posicao][PISTA_REC] == outra_ciclista) {

    int pista_competicao = ciclista->pista;
    int velocidade_entrada = ciclista->velocidade;
    velodromo[ciclista->posicao][pista_competicao] = outra_ciclista;

    velodromo[ciclista->posicao][PISTA_REC] = ciclista;

    outra_ciclista->ativa = 1;
    outra_ciclista->pista = pista_competicao;
    outra_ciclista->velocidade = velocidade_entrada;
    outra_ciclista->voltas = ciclista->voltas;
    outra_ciclista->precisa_revezar = 0;

    ciclista->ativa = 0;
    ciclista->pista = PISTA_REC;
    ciclista->velocidade = 15;
    ciclista->precisa_revezar = 0;
  }

  unlock_metro(ciclista->posicao);
}

// atualiza a contagem de voltas da ciclista equipe da equipe
static void registrar_volta(Ciclista *ciclista) {
  if (!ciclista->ativa)
    return;

  pthread_mutex_lock(&mutex_equipes);

  Equipe *equipe = &equipes[ciclista->equipe - 1];

  ciclista->voltas++;
  equipe->voltas = ciclista->voltas;
  equipe->nova_volta = ciclista->voltas;

  if (ciclista->voltas > 0 && ciclista->voltas % 5 == 0)
    ciclista->precisa_revezar = 1;

  if (ciclista->voltas >= n && !equipe->terminou) {
    equipe->terminou = 1;
    equipe->instante_chegada = tempo_global + 60;
    ciclista->instante_chegada = tempo_global + 60;
    equipes_finalizadas++;
  }

  pthread_mutex_unlock(&mutex_equipes);
}

// tenta avancar a ciclista um metro equipe registra a volta se cruzar a linha
// de chegada
static void mover_ciclista(Ciclista *ciclista) {
  int atual = ciclista->posicao;
  int prox = (ciclista->posicao - 1 + d) % d;
  lock_dois_metros(atual, prox);

  int pista_destino = ciclista->pista;
  int moveu = 0;

  if (velodromo[prox][ciclista->pista] == NULL) {
    moveu = 1;
  } else if (ciclista->ativa) {
    for (int p = ciclista->pista + 1; p < PISTA_REC; p++) {
      if (velodromo[prox][p] == NULL) {
        pista_destino = p;
        moveu = 1;
        break;
      }
    }
  }

  if (moveu) {
    velodromo[atual][ciclista->pista] = NULL;
    velodromo[prox][pista_destino] = ciclista;

    ciclista->posicao = prox;
    ciclista->pista = pista_destino;

    if (prox == 0)
      registrar_volta(ciclista);
  }

  unlock_dois_metros(atual, prox);
}

static void *rotina_ciclista(void *arg) {
  Ciclista *ciclista = arg;
  int ultimo_passo_visto = 0;
  int ms_desde_ultimo_movimento = 0;

  while (1) {
    pthread_mutex_lock(&mutex_sync);

    while (!ciclista->encerrar && ultimo_passo_visto == passo_atual)
      pthread_cond_wait(&cond_novo_passo, &mutex_sync);

    if (ciclista->encerrar) {
      threads_vivas--;
      pthread_cond_broadcast(&cond_passo_pronto);
      pthread_mutex_unlock(&mutex_sync);
      return NULL;
    }

    ultimo_passo_visto = passo_atual;
    pthread_mutex_unlock(&mutex_sync);

    ms_desde_ultimo_movimento += 60;

    if (ms_desde_ultimo_movimento >=
        intervalo_ms_por_metro(ciclista->velocidade)) {
      ms_desde_ultimo_movimento = 0;
      mover_ciclista(ciclista);
      tentar_revezamento(ciclista);

      if (ciclista->ativa && ciclista->velocidade != 15 &&
          ciclista->posicao == 0 && ciclista->voltas < n)
        ciclista->velocidade =
            sorteia_velocidade(ciclista, ciclista->velocidade);
    }

    pthread_mutex_lock(&mutex_sync);
    concluidas_no_passo++;
    if (concluidas_no_passo >= threads_vivas)
      pthread_cond_signal(&cond_passo_pronto);
    pthread_mutex_unlock(&mutex_sync);
  }
}

// aleatoriza o vetor
static void embaralhar(int *v, int n) {
  for (int i = n - 1; i > 0; i--) {
    int j = rand() % (i + 1);

    int tmp = v[i];
    v[i] = v[j];
    v[j] = tmp;
  }
}

static Ciclista *novo_ciclista(int equipe, char letra, int ativa, int pista,
                               int posicao) {
  Ciclista *ciclista = calloc(1, sizeof(Ciclista));

  ciclista->equipe = equipe;
  ciclista->letra = letra;
  ciclista->ativa = ativa;
  ciclista->pista = pista;
  ciclista->posicao = posicao;
  ciclista->velocidade = ativa ? 30 : 15;
  ciclista->instante_chegada = -1;

  return ciclista;
}

// Compara equipes para ordenar o relatorio de uma volta
static int compara_posicao(const void *pa, const void *pb) {
  const int *id_a = pa;
  const int *id_b = pb;
  int a = *id_a;
  int b = *id_b;

  if (equipes[a - 1].voltas != equipes[b - 1].voltas) {
    return equipes[b - 1].voltas - equipes[a - 1].voltas;
  }

  Equipe *equipe_a = &equipes[a - 1];
  Equipe *equipe_b = &equipes[b - 1];

  Ciclista *ciclista_ativa_eq_a;
  Ciclista *ciclista_ativa_eq_b;

  if (equipe_a->a->ativa)
    ciclista_ativa_eq_a = equipe_a->a;
  else
    ciclista_ativa_eq_a = equipe_a->b;

  if (equipe_b->a->ativa)
    ciclista_ativa_eq_b = equipe_b->a;
  else
    ciclista_ativa_eq_b = equipe_b->b;

  int progresso_equipe_a = (d - ciclista_ativa_eq_a->posicao) % d;
  int progresso_equipe_b = (d - ciclista_ativa_eq_b->posicao) % d;

  return progresso_equipe_b - progresso_equipe_a;
}

// compara equipes para ordenar o ranqueamento final
static int compara_final(const void *pa, const void *pb) {
  const int *id_a = pa;
  const int *id_b = pb;
  int a = *id_a;
  int b = *id_b;

  Equipe *equipe_a = &equipes[a - 1];
  Equipe *equipe_b = &equipes[b - 1];

  if (equipe_a->voltas_vencidas != equipe_b->voltas_vencidas)
    return equipe_b->voltas_vencidas - equipe_a->voltas_vencidas;

  if (equipe_a->desempate != equipe_b->desempate)
    return equipe_a->desempate - equipe_b->desempate;

  return a - b;
}

// processa vencedores equipe relat[orios gerados no passo atual
static void processa_voltas_do_passo(void) {
  int maior_volta_nova = 0;

  for (int i = 0; i < k; i++) {
    if (equipes[i].nova_volta > maior_volta_nova)
      maior_volta_nova = equipes[i].nova_volta;
  }

  if (maior_volta_nova == 0)
    return;

  for (int volta = 1; volta <= maior_volta_nova; volta++) {
    int houve_cruzamento = 0;

    for (int i = 0; i < k; i++) {
      if (equipes[i].nova_volta == volta) {
        houve_cruzamento = 1;
        break;
      }
    }

    if (!houve_cruzamento)
      continue;

    int max_voltas = 0;
    for (int i = 0; i < k; i++)
      if (equipes[i].voltas > max_voltas)
        max_voltas = equipes[i].voltas;

    for (int i = 0; i < k; i++) {
      if (equipes[i].nova_volta == volta && equipes[i].voltas == max_voltas)
        equipes[i].voltas_vencidas++;
    }

    if (!eh_debug) {
      int *ids = malloc(k * sizeof(int));
      if (!ids)
        return;

      for (int i = 0; i < k; i++)
        ids[i] = i + 1;
      qsort(ids, k, sizeof(int), compara_posicao);

      printf("Volta %d completada em %ld ms:\n", volta, tempo_global);
      for (int i = 0; i < k; i++) {
        int posicao = i + 1;
        int id_equipe = ids[i];
        Equipe *equipe = &equipes[id_equipe - 1];

        printf("  %2do: equipe %d (%d voltas)\n", posicao, id_equipe,
               equipe->voltas);
      }

      free(ids);
    }
  }

  for (int i = 0; i < k; i++)
    equipes[i].nova_volta = 0;
}

// Marca as ciclistas de equipes finalizadas para encerrar
static void encerra_equipes_finalizadas(void) {
  for (int i = 0; i < k; i++) {
    Equipe *equipe = &equipes[i];

    if (equipe->terminou && !equipe->removida) {
      equipe->a->encerrar = 1;
      equipe->b->encerrar = 1;
      remove_do_velodromo(equipe->a);
      remove_do_velodromo(equipe->b);
      equipe->removida = 1;
    }
  }
}

// Libera memória alocada para o velódromo, equipes equipe mutexes
static void libera_memoria(void) {
  if (mutex_metro) {
    for (int i = 0; i < d; i++)
      pthread_mutex_destroy(&mutex_metro[i]);
    free(mutex_metro);
  }

  for (int i = 0; i < k; i++) {
    free(equipes[i].a);
    free(equipes[i].b);
  }

  free(equipes);

  for (int i = 0; i < d; i++)
    free(velodromo[i]);
  free(velodromo);
}

int main(int argc, char **argv) {
  if (argc < 5) {
    fprintf(stderr, "Uso: %s n d k <i|equipe> [-debug]\n", argv[0]);
    return 1;
  }

  n = atoi(argv[1]);
  d = atoi(argv[2]);
  k = atoi(argv[3]);
  eh_eficiente = (argv[4][0] == 'e');
  eh_debug = (argc >= 6 && strcmp(argv[5], "-debug") == 0);

  srand(time(NULL));
  velodromo = malloc(d * sizeof(Ciclista **));
  for (int i = 0; i < d; i++) {
    velodromo[i] = calloc(N_PISTAS, sizeof(Ciclista *));
  }

  if (eh_eficiente) {
    mutex_metro = malloc(d * sizeof(pthread_mutex_t));

    for (int i = 0; i < d; i++)
      pthread_mutex_init(&mutex_metro[i], NULL);
  }

  equipes = calloc(k, sizeof(Equipe));

  for (int i = 0; i < k; i++)
    equipes[i].desempate = rand();

  int *ordem_ativas = malloc(k * sizeof(int));
  int *ordem_rec = malloc(k * sizeof(int));

  for (int i = 0; i < k; i++) {
    ordem_ativas[i] = i + 1;
    ordem_rec[i] = i + 1;
  }

  embaralhar(ordem_ativas, k);
  embaralhar(ordem_rec, k);

  for (int i = 0; i < k; i++) {
    int equipe_ativa = ordem_ativas[i];
    Ciclista *a = novo_ciclista(equipe_ativa, 'a', 1, i % 5, d - 1 - (i / 5));
    equipes[equipe_ativa - 1].a = a;
    velodromo[a->posicao][a->pista] = a;
  }

  for (int i = 0; i < k; i++) {
    int equipe_rec = ordem_rec[i];
    Ciclista *b = novo_ciclista(equipe_rec, 'b', 0, PISTA_REC, d - 1 - (2 * i));
    equipes[equipe_rec - 1].b = b;
    velodromo[b->posicao][PISTA_REC] = b;
  }
  threads_vivas = 2 * k;

  for (int i = 0; i < k; i++) {
    pthread_create(&equipes[i].a->tid, NULL, rotina_ciclista, equipes[i].a);
    pthread_create(&equipes[i].b->tid, NULL, rotina_ciclista, equipes[i].b);
  }

  free(ordem_ativas);
  free(ordem_rec);

  while (equipes_finalizadas < k) {
    pthread_mutex_lock(&mutex_sync);
    concluidas_no_passo = 0;
    passo_atual++;
    pthread_cond_broadcast(&cond_novo_passo);

    while (concluidas_no_passo < threads_vivas)
      pthread_cond_wait(&cond_passo_pronto, &mutex_sync);

    pthread_mutex_unlock(&mutex_sync);

    tempo_global += 60;

    pthread_mutex_lock(&mutex_equipes);
    processa_voltas_do_passo();
    encerra_equipes_finalizadas();
    pthread_mutex_unlock(&mutex_equipes);

    if (eh_debug) {
      fprintf(stderr, "\nTempo %ld ms\n", tempo_global);

      for (int p = 0; p < N_PISTAS; p++) {
        for (int i = 0; i < d; i++) {
          Ciclista *ciclista = velodromo[i][p];
          if (ciclista)
            fprintf(stderr, "%d%c ", ciclista->equipe, ciclista->letra);
          else
            fprintf(stderr, ". ");
        }

        fprintf(stderr, "\n");
      }
    }
  }

  pthread_mutex_lock(&mutex_sync);
  pthread_cond_broadcast(&cond_novo_passo);
  pthread_mutex_unlock(&mutex_sync);

  for (int i = 0; i < k; i++) {
    pthread_join(equipes[i].a->tid, NULL);
    pthread_join(equipes[i].b->tid, NULL);
  }

  int *ids = malloc(k * sizeof(int));

  for (int i = 0; i < k; i++)
    ids[i] = i + 1;

  qsort(ids, k, sizeof(int), compara_final);

  printf("\n===== RANQUEAMENTO FINAL =====\n");
  for (int i = 0; i < k; i++) {
    int id = ids[i];
    Equipe *equipe = &equipes[id - 1];

    printf("%2do lugar: equipe %d | chegada: %ld ms | voltas vencidas: %d\n",
           i + 1, id, equipe->instante_chegada, equipe->voltas_vencidas);
  }

  free(ids);
  libera_memoria();

  return 0;
}
