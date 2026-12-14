/* BNN V3 - serveur : bataille navale sur TCP. */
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
#include <sys/select.h>
#include <fcntl.h>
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

typedef struct {
    int navire[NB_CASES + 1];
    int intactes[NB_NAVIRES + 1];
    int a_flot;
    char recus[NB_CASES + 1];
} Partie;

static void placer_flotte(Partie *partie)
{
    partie->a_flot = NB_NAVIRES;
    for (int id = 1; id <= NB_NAVIRES; ++id) {
        int taille = longueurs[id - 1];
        for (;;) {
            int vertical = rand() % 2;
            int ligne = rand() % (vertical ? COTE - taille + 1 : COTE);
            int colonne = rand() % (vertical ? COTE : COTE - taille + 1);
            int debut = ligne * COTE + colonne + 1;
            int pas = vertical ? COTE : 1;
            int i = 0;
            while (i < taille && !partie->navire[debut + i * pas]) ++i;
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
    if (--partie->intactes[id] > 0) return "touche";
    --partie->a_flot;
    for (int i = 1; i <= NB_CASES; ++i) {
        if (partie->navire[i] == id) partie->recus[i] = 'C';
    }
    return "coule";
}

/* Les deux flottes restent chez l'arbitre. Chaque client ne recoit que la sienne. */
static int envoyer_flotte(prise_t client, const Partie *flotte)
{
    char message[TAILLE_MSG] = "flotte ";
    for (int n = 1; n <= NB_CASES; ++n) message[6 + n] = (char)('0' + flotte->navire[n]);
    message[7 + NB_CASES] = '\n';
    return envoyer(client, "start\n") && envoyer(client, message);
}

/* Attend sur deux sockets. Le premier est prioritaire s'ils sont tous deux prets.
   Cela permet de reperer aussi le depart d'un joueur qui attend son tour. */
static int attendre(prise_t premier, prise_t second)
{
#ifdef _WIN32
    int limite = 0; /* Winsock ignore ce parametre. */
#else
    if (premier >= FD_SETSIZE || second >= FD_SETSIZE) return -1;
    int limite = (premier > second ? premier : second) + 1;
#endif
    for (;;) {
        fd_set prets;
        FD_ZERO(&prets);
        FD_SET(premier, &prets);
        FD_SET(second, &prets);
        if (select(limite, &prets, NULL, NULL, NULL) >= 0)
            return FD_ISSET(premier, &prets) ? 0 : 1;
        if (!interrompu()) return -1;
    }
}

/* Un spectateur occupe une entrée de select. Trois entrées sont réservées
   aux deux joueurs et au socket qui accepte les nouvelles connexions. */
enum { MAX_SPECTATEURS = FD_SETSIZE - 3 };
typedef struct {
    prise_t prises[MAX_SPECTATEURS];
    int nombre;
} Tribune;

/* La grille des tirs de J1 est la grille des impacts reçus par J2, et inversement.
   Seuls les résultats déjà publics sont copiés : les navires intacts restent secrets.
   Exemple de préfixe : "vue 2 " signifie que le prochain tir appartient à J2.
   Le numéro 0 indique que le dernier tir a terminé la partie. */
static void construire_vue(char vue[TAILLE_MSG], const Partie flottes[2], int prochain)
{
    int pos = snprintf(vue, TAILLE_MSG, "vue %d", prochain);
    for (int joueur = 0; joueur < 2; ++joueur) {
        vue[pos++] = ' ';
        for (int n = 1; n <= NB_CASES; ++n) {
            char impact = flottes[1 - joueur].recus[n];
            vue[pos++] = impact ? impact : '.';
        }
    }
    vue[pos++] = '\n';
    vue[pos] = '\0';
}

static void retirer_spectateur(Tribune *tribune, int i)
{
    fermer_prise(tribune->prises[i]);
    tribune->prises[i] = tribune->prises[--tribune->nombre];
}

static void diffuser(Tribune *tribune, const char *ligne)
{
    /* Parcours inverse : retirer une entrée ne décale pas celles restant à visiter. */
    for (int i = tribune->nombre - 1; i >= 0; --i) {
        if (!envoyer(tribune->prises[i], ligne)) retirer_spectateur(tribune, i);
    }
}

static void accueillir_spectateur(prise_t ecoute, Tribune *tribune, const char *vue)
{
    prise_t s = accept(ecoute, NULL, NULL);
    if (s == PRISE_INVALIDE) return;
    if (tribune->nombre == MAX_SPECTATEURS) {
        envoyer(s, "complet\n");
        fermer_prise(s);
        return;
    }
    /* Un spectateur qui ne lit plus ses messages ne doit pas retarder les joueurs.
       Si son tampon d'envoi est plein, seule sa connexion sera fermée. */
#ifdef _WIN32
    u_long mode = 1;
    int pret = ioctlsocket(s, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(s, F_GETFL);
    int pret = s < FD_SETSIZE && flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
    if (pret && envoyer(s, "spectateur\n") && envoyer(s, vue))
        tribune->prises[tribune->nombre++] = s;
    else
        fermer_prise(s);
}

/* select attend un tir, un départ ou une nouvelle connexion sans scruter en boucle.
   On conserve les octets du tir jusqu'au LF : un message TCP peut arriver en morceaux. */
static int attendre_tir(prise_t ecoute, const prise_t clients[2], int actif,
                        Tribune *tribune, const char *vue, char ligne[TAILLE_MSG])
{
    size_t longueur = 0;
    for (;;) {
        fd_set prets;
        FD_ZERO(&prets);
        FD_SET(ecoute, &prets);
        FD_SET(clients[0], &prets);
        FD_SET(clients[1], &prets);
        for (int i = 0; i < tribune->nombre; ++i) FD_SET(tribune->prises[i], &prets);
#ifdef _WIN32
        int limite = 0;
#else
        int limite = FD_SETSIZE;
#endif
        if (select(limite, &prets, NULL, NULL, NULL) < 0) {
            if (interrompu()) continue;
            return 0;
        }
        /* Le protocole des spectateurs est en lecture seule. Des données
           entrantes ou une fermeture libèrent donc la place de ce spectateur. */
        for (int i = tribune->nombre - 1; i >= 0; --i) {
            if (FD_ISSET(tribune->prises[i], &prets)) retirer_spectateur(tribune, i);
        }
        if (FD_ISSET(clients[1 - actif], &prets)) return 0;
        if (FD_ISSET(ecoute, &prets)) accueillir_spectateur(ecoute, tribune, vue);
        if (!FD_ISSET(clients[actif], &prets)) continue;
        char c;
        int n = (int)recv(clients[actif], &c, 1, 0);
        if (n < 0 && interrompu()) continue;
        if (n <= 0 || c == '\0') return 0;
        if (c == '\n') {
            ligne[longueur] = '\0';
            return 1;
        }
        if (longueur + 1 >= TAILLE_MSG) return 0;
        ligne[longueur++] = c;
    }
}

static void arbitrer(prise_t ecoute, const prise_t clients[2])
{
    Tribune tribune = {0};
    char vue[TAILLE_MSG];
    Partie flottes[2] = {0};
    for (int i = 0; i < 2; ++i) {
        placer_flotte(&flottes[i]);
        if (!envoyer_flotte(clients[i], &flottes[i])) goto interruption;
    }

    int actif = 0;
    construire_vue(vue, flottes, 1);
    for (;;) {
        int autre = 1 - actif;
        char message[TAILLE_MSG];
        if (!envoyer(clients[actif], "tour\n")) break;
        if (!attendre_tir(ecoute, clients, actif, &tribune, vue, message)) break;
        int n = lire_nombre(message, NB_CASES);
        if (!n || flottes[autre].recus[n]) {
            if (!envoyer(clients[actif], "invalide\n")) break;
            continue;
        }
        const char *bilan = subir_tir(&flottes[autre], n);
        snprintf(message, sizeof message, "continue %d %s\n", n, bilan);
        if (!envoyer(clients[actif], message) || !envoyer(clients[autre], message)) break;
        /* Tous les observateurs reçoivent le même tir puis le même état public. */
        snprintf(message, sizeof message, "tir %d en %d : %s\n", actif + 1, n, bilan);
        diffuser(&tribune, message);
        construire_vue(vue, flottes, flottes[autre].a_flot ? autre + 1 : 0);
        diffuser(&tribune, vue);
        if (!flottes[autre].a_flot) {
            const char *victoire = actif == 0 ? "1wins\n" : "2wins\n";
            envoyer(clients[0], victoire);
            envoyer(clients[1], victoire);
            diffuser(&tribune, victoire);
            printf("Victoire du joueur %d.\n", actif + 1);
            goto fin;
        }
        actif = autre;
    }
interruption:
    envoyer(clients[0], "interruption\n");
    envoyer(clients[1], "interruption\n");
    diffuser(&tribune, "interruption\n");
fin:
    while (tribune.nombre) retirer_spectateur(&tribune, tribune.nombre - 1);
}

/* Pendant l'attente de J2, un depart de J1 libere immediatement sa place. */
static void accueillir(prise_t ecoute, prise_t premier)
{
    if (!envoyer(premier, "joueur 1\n")) return;
    if (attendre(premier, ecoute) != 1) return;
    prise_t second;
    do {
        second = accept(ecoute, NULL, NULL);
    } while (second == PRISE_INVALIDE && interrompu());
    if (second == PRISE_INVALIDE) return;
#ifndef _WIN32
    if (second >= FD_SETSIZE) {
        fermer_prise(second);
        return;
    }
#endif
    prise_t clients[2] = {premier, second};
    if (envoyer(second, "joueur 2\n")) arbitrer(ecoute, clients);
    fermer_prise(second);
}

int main(int argc, char **argv)
{
    int port = argc > 1 ? lire_nombre(argv[1], 65535) : PORT_DEFAUT;
    struct sockaddr_in adresse = {0};
    prise_t ecoute;

    if (argc > 2 || !port) {
        fputs("Usage : BNN_serveur_V3 [port]\n", stderr);
        return EXIT_FAILURE;
    }
    if (!reseau_init()) {
        fputs("Impossible d'initialiser les sockets.\n", stderr);
        return EXIT_FAILURE;
    }
    /* Initialiser le generateur une seule fois pour toutes les parties. */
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
    adresse.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(ecoute, (const struct sockaddr *)&adresse, sizeof adresse) != 0 ||
        listen(ecoute, 5) != 0) {
        fprintf(stderr, "Impossible d'ecouter sur le port %d.\n", port);
        fermer_prise(ecoute);
        reseau_fin();
        return EXIT_FAILURE;
    }
    printf("Serveur BNN V3 en ecoute sur le port %d (Ctrl+C pour arreter).\n", port);
    fflush(stdout);

    /* Traiter une paire de joueurs, puis accepter la paire suivante. */
    for (;;) {
        prise_t client = accept(ecoute, NULL, NULL);
        if (client == PRISE_INVALIDE) {
            if (interrompu()) continue;
            fputs("Erreur d'acceptation d'un client.\n", stderr);
            break;
        }
        accueillir(ecoute, client);
        fermer_prise(client);
        puts("En attente d'une nouvelle paire.");
        fflush(stdout);
    }

    fermer_prise(ecoute);
    reseau_fin();
    return EXIT_FAILURE;
}
