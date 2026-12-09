# BNN V1 — Bataille navale en réseau

Le client (joueur 1) et le serveur (joueur 2) jouent à la bataille navale en TCP.
Chacun dispose de cinq navires placés automatiquement et de deux grilles pour
suivre sa flotte et ses tirs. La partie se termine quand une flotte est coulée.

## Windows (PowerShell)

Dans le dossier extrait, avec **GCC/MinGW-w64** déjà disponible :

    gcc -std=c11 -Wall -Wextra BNN_serveur_V1.c -o BNN_serveur_V1.exe -lws2_32
    gcc -std=c11 -Wall -Wextra BNN_client_V1.c -o BNN_client_V1.exe -lws2_32

Ou, depuis une **Developer PowerShell for Visual Studio** (MSVC récent) :

    cl /nologo /W4 /std:c11 BNN_serveur_V1.c /Fe:BNN_serveur_V1.exe
    cl /nologo /W4 /std:c11 BNN_client_V1.c /Fe:BNN_client_V1.exe

Terminal 1 : .\BNN_serveur_V1.exe
Terminal 2 : .\BNN_client_V1.exe

## Linux/macOS

    cc -std=c11 -Wall -Wextra -Wpedantic BNN_serveur_V1.c -o BNN_serveur_V1
    cc -std=c11 -Wall -Wextra -Wpedantic BNN_client_V1.c -o BNN_client_V1

Terminal 1 : ./BNN_serveur_V1
Terminal 2 : ./BNN_client_V1

## Jouer

1. Lance le serveur puis le client, chacun dans son terminal.
2. Côté client, choisis une case de 1 à 100. Le serveur communique le résultat
   et joue à son tour. Les deux grilles sont mises à jour après chaque échange.
3. La partie se termine dès que les cinq bateaux d'un joueur sont coulés.
   Tu peux aussi saisir `q` pour quitter. Relance le client pour une nouvelle partie.

Le port par défaut est 5050. Pour jouer depuis un autre PC, passe l'IPv4 du
serveur au client, par exemple `.\BNN_client_V1.exe 192.168.1.20`.
Le détail des échanges est dans [l'organigramme V1](BNN_organigramme_V1.pdf).
