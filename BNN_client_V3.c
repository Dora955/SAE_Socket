/* BNN V3 - client : bataille navale sur TCP. */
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

enum { COTE = 10, NB_CASES = COTE * COTE, PORT_DEFAUT = 5050, TAILLE_MSG = 256 };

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

typedef struct {
    int navire[NB_CASES + 1];
    char recus[NB_CASES + 1];
    char tirs[NB_CASES + 1];
} Partie;

static char marque_bilan(const char *bilan)
{
    if (strcmp(bilan, "rate") == 0) return 'o';
    if (strcmp(bilan, "touche") == 0) return 'X';
    if (strcmp(bilan, "coule") == 0) return 'C';
    return 0;
}

static void afficher_grilles(const Partie *partie)
{
    puts("\n         Mes bateaux                       Mes tirs");
    for (int ligne = 0; ligne < COTE; ++ligne) {
        for (int col = 1; col <= COTE; ++col) {
            int n = ligne * COTE + col;
            char symbole = partie->recus[n];
            if (!symbole) symbole = partie->navire[n] ? 'B' : '.';
            printf("%3c", symbole);
        }
        printf("    ");
        for (int col = 1; col <= COTE; ++col) {
            int n = ligne * COTE + col;
            if (partie->tirs[n]) printf("%4c", partie->tirs[n]);
            else printf("%4d", n);
        }
        putchar('\n');
    }
    puts("B = bateau, . = mer, o = rate, X = touche, C = coup de grace.");
}

/* Retourne 0 si le joueur quitte. Les erreurs de saisie restent locales. */
static int demander_tir(const Partie *partie)
{
    char saisie[64];
    for (;;) {
        printf("\nTon tir (1-100, q pour quitter) : ");
        fflush(stdout);
        if (!fgets(saisie, sizeof saisie, stdin)) return 0;
        if (!strchr(saisie, '\n') && !feof(stdin)) {
            int c;
            while ((c = getchar()) != '\n' && c != EOF) {}
            puts("Saisie trop longue.");
            continue;
        }
        saisie[strcspn(saisie, "\r\n")] = '\0';
        if (!strcmp(saisie, "q") || !strcmp(saisie, "Q")) return 0;
        int n = lire_nombre(saisie, NB_CASES);
        if (!n) puts("Case invalide.");
        else if (partie->tirs[n]) puts("Case deja jouee.");
        else return n;
    }
}

/* Extrait la case et le bilan de la ligne « continue n bilan ». */
static int lire_replique(char *message, int *tir, char *marque)
{
    if (strncmp(message, "continue ", 9)) return 0;
    char *numero = message + 9;
    char *espace = strchr(numero, ' ');
    if (!espace) return 0;
    *espace = '\0';
    *tir = lire_nombre(numero, NB_CASES);
    *marque = marque_bilan(espace + 1);
    return *tir && *marque;
}

/* Les identifiants des navires servent a marquer tous leurs segments une fois coules. */
static int lire_flotte(Partie *partie, const char *message)
{
    if (strncmp(message, "flotte ", 7) || strlen(message + 7) != NB_CASES) return 0;
    for (int n = 1; n <= NB_CASES; ++n) {
        int id = message[6 + n] - '0';
        if (id < 0 || id > 5) return 0;
        partie->navire[n] = id;
    }
    return 1;
}

static void noter_impact(Partie *partie, int n, char marque)
{
    partie->recus[n] = marque;
    if (marque == 'C') {
        int id = partie->navire[n];
        for (int i = 1; i <= NB_CASES; ++i) {
            if (partie->navire[i] == id) partie->recus[i] = 'C';
        }
    }
}

/* Une vue contient le prochain joueur puis deux grilles de 100 caractères.
   Chaque colonne représente les tirs d'un camp. Un point est une case inexplorée.
   L'arbitre envoie aussi cette vue à l'arrivée, même si plusieurs tours ont déjà eu lieu. */
static int afficher_vue(const char *ligne)
{
    if (strlen(ligne) != 7 + 2 * NB_CASES || strncmp(ligne, "vue ", 4) ||
        ligne[4] < '0' || ligne[4] > '2' || ligne[5] != ' ' ||
        ligne[6 + NB_CASES] != ' ') return 0;
    const char *j1 = ligne + 6;
    const char *j2 = j1 + NB_CASES + 1;
    if (strspn(j1, ".oXC") != NB_CASES || strspn(j2, ".oXC") != NB_CASES) return 0;
    puts("\n     Tirs du joueur 1             Tirs du joueur 2");
    for (int row = 0; row < COTE; ++row) {
        int debut = row * COTE;
        printf("%3d |", debut + 1);
        for (int col = 0; col < COTE; ++col) printf(" %c", j1[debut + col]);
        printf("     %3d |", debut + 1);
        for (int col = 0; col < COTE; ++col) printf(" %c", j2[debut + col]);
        putchar('\n');
    }
    puts(". = inconnu, o = rate, X = touche, C = bateau coule.");
    if (ligne[4] != '0') printf("Au tour du joueur %c.\n", ligne[4]);
    return 1;
}

/* Le rôle est attribué par le serveur. Dans ce chemin le client ne lit jamais
   le clavier et n'envoie aucun tir : il suit uniquement les événements publics. */
static int observer(prise_t prise)
{
    char message[TAILLE_MSG];
    puts("Mode spectateur : suivi de la partie en direct.");
    fflush(stdout);
    while (recevoir(prise, message, sizeof message) == 1) {
        if (!strncmp(message, "vue ", 4)) {
            if (!afficher_vue(message)) break;
        } else if (!strncmp(message, "tir ", 4)) {
            printf("Tir du joueur %s\n", message + 4);
        } else if (!strcmp(message, "1wins") || !strcmp(message, "2wins")) {
            printf("Victoire du joueur %c !\n", message[0]);
            return EXIT_SUCCESS;
        } else if (!strcmp(message, "interruption")) {
            puts("Partie interrompue.");
            return EXIT_SUCCESS;
        } else break;
        fflush(stdout);
    }
    fputs("Suivi interrompu : connexion fermee ou message invalide.\n", stderr);
    return EXIT_FAILURE;
}

static int jouer(prise_t prise)
{
    char message[TAILLE_MSG];
    Partie partie = {0};
    if (recevoir(prise, message, sizeof message) != 1) goto erreur;
    if (!strcmp(message, "spectateur")) return observer(prise);
    if (!strcmp(message, "complet")) {
        puts("Toutes les places de spectateur sont occupees.");
        return EXIT_SUCCESS;
    }
    if (strcmp(message, "joueur 1") && strcmp(message, "joueur 2")) goto erreur;
    printf("Vous etes le %s. En attente du debut de partie.\n", message);
    fflush(stdout);
    if (recevoir(prise, message, sizeof message) != 1 || strcmp(message, "start") ||
        recevoir(prise, message, sizeof message) != 1 || !lire_flotte(&partie, message)) goto erreur;
    afficher_grilles(&partie);
    fflush(stdout);

    /* Un seul tir peut etre en attente. En dehors de ce cas, le bilan
       annonce par l'arbitre concerne un impact sur nos propres bateaux. */
    int tir_en_attente = 0;
    while (recevoir(prise, message, sizeof message) == 1) {
        if (!strcmp(message, "tour")) {
            if (tir_en_attente) goto erreur;
            tir_en_attente = demander_tir(&partie);
            if (!tir_en_attente) return EXIT_SUCCESS;
            snprintf(message, sizeof message, "%d\n", tir_en_attente);
            if (!envoyer(prise, message)) goto erreur;
        } else if (!strcmp(message, "invalide")) {
            puts("Tir refuse par l'arbitre.");
            tir_en_attente = 0;
        } else if (!strcmp(message, "1wins") || !strcmp(message, "2wins")) {
            printf("Victoire du joueur %c !\n", message[0]);
            return EXIT_SUCCESS;
        } else if (!strcmp(message, "interruption")) {
            puts("Partie interrompue : l'autre joueur a quitte ou la communication a echoue.");
            return EXIT_SUCCESS;
        } else {
            int n;
            char marque;
            if (!lire_replique(message, &n, &marque)) goto erreur;
            if (tir_en_attente) {
                if (tir_en_attente != n) goto erreur;
                partie.tirs[n] = marque;
                tir_en_attente = 0;
                printf("Votre tir en %d : %c\n", n, marque);
            } else {
                if (partie.recus[n] || (marque == 'o') != (partie.navire[n] == 0)) goto erreur;
                noter_impact(&partie, n, marque);
                printf("Tir adverse en %d : %c\n", n, marque);
            }
            afficher_grilles(&partie);
        }
        fflush(stdout);
    }
erreur:
    fputs("Connexion interrompue ou message de l'arbitre invalide.\n", stderr);
    return EXIT_FAILURE;
}

int main(int argc, char **argv)
{
    const char *ip = argc > 1 ? argv[1] : "127.0.0.1";
    int port = argc > 2 ? lire_nombre(argv[2], 65535) : PORT_DEFAUT;
    struct sockaddr_in adresse = {0};
    prise_t prise;
    int resultat;

    if (argc > 3 || !port) {
        fputs("Usage : BNN_client_V3 [IPv4_serveur] [port]\n", stderr);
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
