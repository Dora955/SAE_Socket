/* BNN V0 - Serveur (joueur 2). Un client a la fois, sans fin de partie. */
/* Sockets TCP natives : Winsock sous Windows, sockets POSIX ailleurs. */
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifdef _MSC_VER
#pragma comment(lib, "Ws2_32.lib")
#endif
typedef SOCKET prise_t;
#define PRISE_INVALIDE INVALID_SOCKET
#define fermer_prise closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int prise_t;
#define PRISE_INVALIDE (-1)
#define fermer_prise close
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COTE = 10, NB_CASES = COTE * COTE, PORT_DEFAUT = 5050, TAILLE_MSG = 32 };

static int reseau_init(void)
{
#ifdef _WIN32
    WSADATA donnees;
    return WSAStartup(MAKEWORD(2, 2), &donnees) == 0;
#else
    /* Une coupure pendant send() doit produire une erreur, pas tuer le serveur. */
    return signal(SIGPIPE, SIG_IGN) != SIG_ERR;
#endif
}

static void reseau_fin(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

static int interrompu(void)
{
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

/* TCP est un flux : send() peut n'envoyer qu'une partie du message. */
static int envoyer(prise_t prise, const char *message)
{
    size_t reste = strlen(message);
    while (reste > 0) {
        int n = (int)send(prise, message, (int)reste, 0);
        if (n < 0 && interrompu()) continue;
        if (n <= 0) return 0;
        message += n;
        reste -= (size_t)n;
    }
    return 1;
}

/* Lit jusqu'au LF, sans consommer le message suivant.
   1 = ligne complete ; 0 = deconnexion propre ; -1 = erreur/protocole. */
static int recevoir(prise_t prise, char *ligne, size_t taille)
{
    size_t i = 0;
    for (;;) {
        char c;
        int n = (int)recv(prise, &c, 1, 0);
        if (n < 0 && interrompu()) continue;
        if (n < 0) return -1;
        if (n == 0) return i == 0 ? 0 : -1;
        if (c == '\n') {
            ligne[i] = '\0';
            return 1;
        }
        if (c == '\0' || i + 1 >= taille) return -1;
        ligne[i++] = c;
    }
}

/* Accepte uniquement un entier decimal dans l'intervalle 1..max. */
static int lire_nombre(const char *texte, int max)
{
    char *fin;
    long n;
    if (*texte == '\0' || strspn(texte, "0123456789") != strlen(texte)) return 0;
    errno = 0;
    n = strtol(texte, &fin, 10);
    if (errno || *fin || n < 1 || n > max) return 0;
    return (int)n;
}
#include <time.h>

/* Pioche aleatoire sans remise. On la recharge apres 100 tirs. */
static int tir_aleatoire(int cases[NB_CASES], int *restantes)
{
    if (*restantes == 0) {
        for (int i = 0; i < NB_CASES; ++i) cases[i] = i + 1;
        *restantes = NB_CASES;
    }
    int index = rand() % *restantes;
    int tir = cases[index];
    cases[index] = cases[--*restantes];
    return tir;
}

static void servir_client(prise_t client)
{
    char message[TAILLE_MSG];
    int cases[NB_CASES];
    int restantes = 0;
    int recu;

    if (!envoyer(client, "start\n")) return;
    /* Le joueur 2 ne joue qu'apres reception du tir du joueur 1. */
    while ((recu = recevoir(client, message, sizeof message)) == 1) {
        int tir_client = lire_nombre(message, NB_CASES);
        int tir_serveur;
        if (!tir_client) {
            fputs("Tir client invalide : fermeture de la connexion.\n", stderr);
            return;
        }
        printf("Tir du client : %d\n", tir_client);
        fflush(stdout);
        tir_serveur = tir_aleatoire(cases, &restantes);
        snprintf(message, sizeof message, "%d\n", tir_serveur);
        if (!envoyer(client, message)) return;
    }
    if (recu < 0) fputs("Connexion interrompue ou message incomplet.\n", stderr);
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? lire_nombre(argv[1], 65535) : PORT_DEFAUT;
    struct sockaddr_in adresse = {0};
    prise_t ecoute;

    if (argc > 2 || !port) {
        fputs("Usage : BNN_serveur_V0 [port]\n", stderr);
        return EXIT_FAILURE;
    }
    if (!reseau_init()) {
        fputs("Impossible d'initialiser les sockets.\n", stderr);
        return EXIT_FAILURE;
    }
    srand((unsigned int)time(NULL));
    ecoute = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ecoute == PRISE_INVALIDE) {
        fputs("Impossible de creer le socket d'ecoute.\n", stderr);
        reseau_fin();
        return EXIT_FAILURE;
    }
#ifndef _WIN32
    {
        int oui = 1;
        (void)setsockopt(ecoute, SOL_SOCKET, SO_REUSEADDR, &oui, sizeof oui);
    }
#endif
    adresse.sin_family = AF_INET;
    adresse.sin_port = htons((unsigned short)port);
    adresse.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(ecoute, (const struct sockaddr *)&adresse, sizeof adresse) != 0 ||
        listen(ecoute, 5) != 0) {
        fprintf(stderr, "Impossible d'ecouter sur le port %d.\n", port);
        fermer_prise(ecoute);
        reseau_fin();
        return EXIT_FAILURE;
    }
    printf("Serveur BNN V0 en ecoute sur le port %d (Ctrl+C pour arreter).\n", port);
    fflush(stdout);

    /* Fermer seulement le socket du client, puis retourner dans accept(). */
    for (;;) {
        prise_t client = accept(ecoute, NULL, NULL);
        if (client == PRISE_INVALIDE) {
            if (interrompu()) continue;
            fputs("Erreur d'acceptation d'un client.\n", stderr);
            break;
        }
        puts("Client connecte.");
        servir_client(client);
        fermer_prise(client);
        puts("Client deconnecte. En attente d'un autre client.");
        fflush(stdout);
    }

    fermer_prise(ecoute);
    reseau_fin();
    return EXIT_FAILURE;
}
