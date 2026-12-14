/* BNN V1 - serveur : bataille navale sur TCP. */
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

/* Pioche sans remise : une case tiree ne pourra plus etre choisie. */
static int piocher(int cases[], int *restantes)
{
    int indice = rand() % *restantes;
    int numero = cases[indice];
    /* La dernière case disponible prend la place de celle tirée. Le prochain
       tirage porte sur une entrée de moins et ne peut plus choisir la case retirée. */
    cases[indice] = cases[--*restantes];
    return numero;
}

static void servir_client(prise_t client)
{
    /* Chaque connexion démarre avec deux grilles vierges et une nouvelle pioche. */
    Partie partie = {0};
    char message[TAILLE_MSG];
    int cases[NB_CASES];
    int restantes = NB_CASES;
    for (int i = 0; i < NB_CASES; ++i) cases[i] = i + 1;
    placer_flotte(&partie);
    if (!envoyer(client, "start\n")) return;
    afficher_grilles(&partie);

    while (recevoir(client, message, sizeof message) == 1) {
        int tir = lire_nombre(message, NB_CASES);
        if (!tir || partie.recus[tir] || !restantes) {
            fputs("Tir client invalide.\n", stderr);
            return;
        }
        const char *bilan = subir_tir(&partie, tir);
        printf("Tir du client : %d (%s)\n", tir, bilan);
        /* Si le dernier bateau du serveur a coulé, le client gagne avant toute riposte. */
        if (!partie.a_flot) {
            if (!envoyer(client, "1wins\n")) return;
            afficher_grilles(&partie);
            puts("Victoire du joueur 1 !");
            return;
        }

        /* Exemple : « continue 42 touche » annonce que le serveur tire en 42
           et que le tir précédent du client a touché un bateau du serveur. */
        int riposte = piocher(cases, &restantes);
        snprintf(message, sizeof message, "continue %d %s\n", riposte, bilan);
        if (!envoyer(client, message) || recevoir(client, message, sizeof message) != 1) return;
        /* Seul le client connaît sa flotte. Sa réponse donne le résultat de
           notre riposte, ou 2wins si nous venons de couler son dernier bateau. */
        if (!strcmp(message, "2wins")) {
            partie.tirs[riposte] = 'C';
            afficher_grilles(&partie);
            puts("Victoire du joueur 2 !");
            return;
        }
        char marque = marque_bilan(message);
        if (!marque) {
            fputs("Bilan du client invalide.\n", stderr);
            return;
        }
        partie.tirs[riposte] = marque;
        afficher_grilles(&partie);
    }
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? lire_nombre(argv[1], 65535) : PORT_DEFAUT;
    struct sockaddr_in adresse = {0};
    prise_t ecoute;

    if (argc > 2 || !port) {
        fputs("Usage : BNN_serveur_V1 [port]\n", stderr);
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
    /* bind associe le socket au port sur toutes les interfaces IPv4 locales.
       listen le met en écoute ; accept fournira un autre socket pour la partie. */
    adresse.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(ecoute, (const struct sockaddr *)&adresse, sizeof adresse) != 0 ||
        listen(ecoute, 5) != 0) {
        fprintf(stderr, "Impossible d'ecouter sur le port %d.\n", port);
        fermer_prise(ecoute);
        reseau_fin();
        return EXIT_FAILURE;
    }
    printf("Serveur BNN V1 en ecoute sur le port %d (Ctrl+C pour arreter).\n", port);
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
