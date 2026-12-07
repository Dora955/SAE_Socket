/* BNN V0 - Client (joueur 1). Protocole : start\n puis un numero par ligne. */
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

/* La grille affiche uniquement les tirs du client, sans bateaux ni score. */
static void afficher_grille(const unsigned char grille[NB_CASES + 1])
{
    puts("\nGrille de tir (X = case jouee)");
    for (int case_no = 1; case_no <= NB_CASES; ++case_no) {
        if (grille[case_no]) printf("  X ");
        else printf("%3d ", case_no);
        if (case_no % COTE == 0) putchar('\n');
    }
}

static int jouer(prise_t prise)
{
    char message[TAILLE_MSG];
    unsigned char grille[NB_CASES + 1] = {0};
    int nb_cochees = 0;

    if (recevoir(prise, message, sizeof message) != 1 || strcmp(message, "start") != 0) {
        fputs("Le serveur n'a pas envoye le message start.\n", stderr);
        return EXIT_FAILURE;
    }
    puts("Partie demarree.");
    afficher_grille(grille);

    for (;;) {
        char saisie[64];
        int tir;
        int tir_serveur;

        printf("\nTon tir (1-%d, q pour quitter) : ", NB_CASES);
        fflush(stdout);
        if (fgets(saisie, sizeof saisie, stdin) == NULL) return EXIT_SUCCESS;
        if (!strchr(saisie, '\n') && !feof(stdin)) {
            int c;
            while ((c = getchar()) != '\n' && c != EOF) {}
            puts("Saisie trop longue.");
            continue;
        }
        saisie[strcspn(saisie, "\r\n")] = '\0';
        if (strcmp(saisie, "q") == 0 || strcmp(saisie, "Q") == 0) return EXIT_SUCCESS;
        tir = lire_nombre(saisie, NB_CASES);
        if (!tir) {
            puts("Case invalide.");
            continue;
        }
        if (grille[tir] && nb_cochees < NB_CASES) {
            puts("Case deja jouee.");
            continue;
        }

        /* D'abord envoyer notre tir, puis attendre celui de l'adversaire. */
        snprintf(message, sizeof message, "%d\n", tir);
        if (!envoyer(prise, message)) {
            fputs("Impossible d'envoyer le tir.\n", stderr);
            return EXIT_FAILURE;
        }
        if (!grille[tir]) ++nb_cochees;
        grille[tir] = 1;
        afficher_grille(grille);
        /* Quand tout est coche, on garde la grille pleine : la V0 ne se termine pas. */
        if (nb_cochees == NB_CASES) puts("Grille pleine : les cases peuvent etre rejouees.");

        if (recevoir(prise, message, sizeof message) != 1 ||
            !(tir_serveur = lire_nombre(message, NB_CASES))) {
            fputs("Serveur deconnecte ou tir du serveur invalide.\n", stderr);
            return EXIT_FAILURE;
        }
        printf("Tir du serveur : %d\n", tir_serveur);
    }
}

int main(int argc, char **argv)
{
    const char *ip = argc > 1 ? argv[1] : "127.0.0.1";
    int port = argc > 2 ? lire_nombre(argv[2], 65535) : PORT_DEFAUT;
    struct sockaddr_in adresse = {0};
    prise_t prise;
    int resultat;

    if (argc > 3 || !port) {
        fputs("Usage : BNN_client_V0 [IPv4_serveur] [port]\n", stderr);
        return EXIT_FAILURE;
    }
    if (!reseau_init()) {
        fputs("Impossible d'initialiser les sockets.\n", stderr);
        return EXIT_FAILURE;
    }
    adresse.sin_family = AF_INET;
    adresse.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, ip, &adresse.sin_addr) != 1) {
        fputs("Adresse IPv4 invalide.\n", stderr);
        reseau_fin();
        return EXIT_FAILURE;
    }
    prise = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (prise == PRISE_INVALIDE) {
        fputs("Impossible de creer le socket client.\n", stderr);
        reseau_fin();
        return EXIT_FAILURE;
    }
    if (connect(prise, (const struct sockaddr *)&adresse, sizeof adresse) != 0) {
        fprintf(stderr, "Connexion impossible a %s:%d.\n", ip, port);
        resultat = EXIT_FAILURE;
    } else {
        resultat = jouer(prise);
    }
    fermer_prise(prise);
    reseau_fin();
    return resultat;
}
