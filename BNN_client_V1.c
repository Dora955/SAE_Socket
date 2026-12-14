/* BNN V1 - client : bataille navale sur TCP. */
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
#include <time.h>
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
        /* Reprendre au premier octet encore à envoyer si send a fait un envoi partiel. */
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

/* Les navires occupent des cases consecutives d'une meme ligne ou colonne.
   navire vaut 0 pour la mer, sinon l'identifiant du bateau (1 a 5). */
enum { NB_NAVIRES = 5 };
static const int longueurs[NB_NAVIRES] = {5, 4, 3, 3, 2};

/* Chaque joueur garde sa flotte secrète. Les cases vont de 1 à 100, d'où les tableaux de 101 cases.
   recus décrit les impacts sur notre flotte et tirs les résultats annoncés par l'adversaire. */
typedef struct {
    int navire[NB_CASES + 1];
    int intactes[NB_NAVIRES + 1];
    int a_flot;
    char recus[NB_CASES + 1];
    char tirs[NB_CASES + 1];
} Partie;

static void placer_flotte(Partie *partie)
{
    partie->a_flot = NB_NAVIRES;
    for (int id = 1; id <= NB_NAVIRES; ++id) {
        int taille = longueurs[id - 1];
        for (;;) {
            int vertical = rand() % 2;
            /* Pour un bateau vertical de 5 cases, seules les lignes de départ 0 à 5 conviennent.
               À l'horizontale, la même limite porte sur la colonne. */
            int ligne = rand() % (vertical ? COTE - taille + 1 : COTE);
            int colonne = rand() % (vertical ? COTE : COTE - taille + 1);
            int debut = ligne * COTE + colonne + 1;
            /* Deux cases voisines diffèrent de 1 sur une ligne et de 10 sur une colonne. */
            int pas = vertical ? COTE : 1;
            int i = 0;
            while (i < taille && !partie->navire[debut + i * pas]) ++i;
            /* Une case occupée suffit pour abandonner cet emplacement et en tirer un autre. */
            if (i != taille) continue;
            for (i = 0; i < taille; ++i) partie->navire[debut + i * pas] = id;
            partie->intactes[id] = taille;
            break;
        }
    }
}

/* Un tir valide ne peut atteindre chaque segment qu'une fois. */
static const char *subir_tir(Partie *partie, int case_no)
{
    int id = partie->navire[case_no];
    if (!id) {
        partie->recus[case_no] = 'o';
        return "rate";
    }
    partie->recus[case_no] = 'X';
    /* intactes[id] compte les segments encore à toucher sur ce bateau.
       Au dernier impact, le bateau coule et toute sa coque passe au symbole C. */
    if (--partie->intactes[id] > 0) return "touche";
    --partie->a_flot;
    for (int i = 1; i <= NB_CASES; ++i) {
        if (partie->navire[i] == id) partie->recus[i] = 'C';
    }
    return "coule";
}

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

/* La reponse contient le tir du serveur puis le bilan du dernier tir client. */
static int lire_replique(char *message, int *tir, char *marque)
{
    if (strncmp(message, "continue ", 9)) return 0;
    char *numero = message + 9;
    char *espace = strchr(numero, ' ');
    if (!espace) return 0;
    /* Dans « continue 42 touche », on sépare « 42 » de « touche » pour lire
       la case visée par le serveur et le résultat de notre tir précédent. */
    *espace = '\0';
    *tir = lire_nombre(numero, NB_CASES);
    *marque = marque_bilan(espace + 1);
    return *tir && *marque;
}

/* Début de la partie : le client joue en premier après réception de « start ». */
static int jouer(prise_t prise)
{
    Partie partie = {0};
    char message[TAILLE_MSG];
    if (recevoir(prise, message, sizeof message) != 1 || strcmp(message, "start")) {
        fputs("Message start attendu.\n", stderr);
        return EXIT_FAILURE;
    }
    placer_flotte(&partie);
    afficher_grilles(&partie);
    /* Un passage correspond à un tour des deux joueurs. La boucle se termine
       sur une victoire, un abandon ou une erreur de communication. */
    for (;;) {
        int tir = demander_tir(&partie);
        if (!tir) return EXIT_SUCCESS;
        snprintf(message, sizeof message, "%d\n", tir);
        if (!envoyer(prise, message) || recevoir(prise, message, sizeof message) != 1) break;
        /* Le serveur annonce 1wins dès que notre tir coule son dernier bateau.
           La partie se termine avant la riposte. */
        if (!strcmp(message, "1wins")) {
            partie.tirs[tir] = 'C';
            afficher_grilles(&partie);
            puts("Victoire du joueur 1 !");
            return EXIT_SUCCESS;
        }
        int riposte;
        char marque;
        if (!lire_replique(message, &riposte, &marque) || partie.recus[riposte]) break;
        /* Deux cases peuvent changer : notre tir sur la grille de droite,
           puis la riposte adverse sur notre flotte à gauche. */
        partie.tirs[tir] = marque;
        const char *bilan = subir_tir(&partie, riposte);
        printf("Tir du serveur : %d (%s)\n", riposte, bilan);
        afficher_grilles(&partie);
        /* Le client connaît sa propre flotte : il confirme la victoire du serveur
           par 2wins, ou lui renvoie le bilan de la riposte avant de rejouer. */
        if (!partie.a_flot) {
            if (!envoyer(prise, "2wins\n")) break;
            puts("Victoire du joueur 2 !");
            return EXIT_SUCCESS;
        }
        snprintf(message, sizeof message, "%s\n", bilan);
        if (!envoyer(prise, message)) break;
    }
    fputs("Connexion interrompue ou reponse du serveur invalide.\n", stderr);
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
        fputs("Usage : BNN_client_V1 [IPv4_serveur] [port]\n", stderr);
        return EXIT_FAILURE;
    }
    if (!reseau_init()) {
        fputs("Impossible d'initialiser les sockets.\n", stderr);
        return EXIT_FAILURE;
    }
    /* Deux processus lances dans la meme seconde doivent avoir des flottes distinctes. */
#ifdef _WIN32
    srand((unsigned int)time(NULL) ^ (unsigned int)GetCurrentProcessId());
#else
    srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
#endif
    /* connect utilise l'IPv4 du serveur sous forme binaire (inet_pton)
       et le port dans l'ordre des octets du réseau (htons). */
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
