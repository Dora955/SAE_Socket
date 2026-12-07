# BNN V0 — Bataille navale en réseau

Deux programmes C indépendants, avec des sockets TCP natives : le client est le
joueur 1, le serveur le joueur 2. Le PDF montre le sens des messages et les
boucles. Aucun bateau, score ni fin de partie automatique en V0.

## Windows (PowerShell)

Dans le dossier extrait, avec **GCC/MinGW-w64** déjà disponible :

    gcc -std=c11 -Wall -Wextra BNN_serveur_V0.c -o BNN_serveur_V0.exe -lws2_32
    gcc -std=c11 -Wall -Wextra BNN_client_V0.c -o BNN_client_V0.exe -lws2_32

Ou, depuis une **Developer PowerShell for Visual Studio** (MSVC récent) :

    cl /nologo /W4 /std:c11 BNN_serveur_V0.c /Fe:BNN_serveur_V0.exe
    cl /nologo /W4 /std:c11 BNN_client_V0.c /Fe:BNN_client_V0.exe

Terminal 1 : .\BNN_serveur_V0.exe
Terminal 2 : .\BNN_client_V0.exe

## Linux/macOS

    cc -std=c11 -Wall -Wextra -Wpedantic BNN_serveur_V0.c -o BNN_serveur_V0
    cc -std=c11 -Wall -Wextra -Wpedantic BNN_client_V0.c -o BNN_client_V0

Terminal 1 : ./BNN_serveur_V0
Terminal 2 : ./BNN_client_V0

## Démo et protocole

1. Lance le serveur, puis le client : il affiche une grille sans aucun X.
2. Saisis 7 puis 42 : chaque case se transforme en X dans la grille. Le serveur
   affiche le numéro reçu et le client affiche le numéro choisi par le serveur.
3. Saisis q, puis relance le client : le serveur accepte la nouvelle connexion
   sans redémarrage. Ctrl+C arrête le serveur.

La première ligne envoyée est start, puis chaque tir est un numéro de 1 à 100.
Le caractère LF (saut de ligne) délimite les messages : TCP fournit un flux
d’octets, pas des messages. Le port est 5050 par défaut. Pour jouer entre deux
PC du même réseau de confiance, passe l’IPv4 du serveur au client
(exemple Windows : .\BNN_client_V0.exe 192.168.1.20). Le serveur doit être
joignable sur le port choisi. Pour changer le port, passe-le en premier argument
au serveur et en deuxième argument au client après l’adresse IPv4.
