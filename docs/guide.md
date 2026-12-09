# Guide d'utilisation de FastShell

Retour à la [présentation](../README.md).


## Utilisateurs partagés et profils d'équipement

- **Utilisateurs partagés** (Session → Manage users…, ou « Manage… » dans la boîte de session) :
  on enregistre une fois un compte (nom d'utilisateur, mot de passe chiffré, clé privée), puis
  on le choisit dans « Saved user » pour chaque session SSH. Changer le mot de passe à un seul
  endroit met à jour toutes les sessions qui l'utilisent.
- **Profils d'équipement** (Session → Manage device profiles…) : **Cisco** et **FS** sont fournis,
  et on peut en créer d'autres. Le profil choisi dans « Device » :
  - affiche une étiquette colorée (CISCO, FS…) à côté de la session dans l'arbre, et donne sa
    couleur à l'onglet ;
  - en **série**, remplit les réglages de la console : Cisco 9600 8N1, FS 115200 8N1, sans
    contrôle de flux. Le profil peut aussi envoyer CR LF pour Entrée et ^H pour Retour arrière ;
  - en **SSH**, ne change rien, comme PuTTY.

  Le profil FS suit la documentation FS (S3900, S5850) : 115200 bauds, 8N1, sans contrôle de
  flux. Retour arrière envoie DEL comme PuTTY ; si un équipement ne l'accepte pas, clic droit
  sur l'onglet série → « Backspace sends ^H » pour basculer sans modifier la session.

  Les profils fournis sont modifiables, et vos réglages sont conservés.

## Organiser, partager, ouvrir à plusieurs

- **Rechercher une session** (Ctrl+Shift+P, ou le champ *Search* du panneau Session) : les mots,
  dans n'importe quel ordre, sont cherchés dans le nom, le dossier, l'adresse, le système (icône :
  `cisco`, `fs`, `ubuntu`…, et l'étiquette) et le type (`ssh`, `serial`…). Les séparateurs et les
  zéros ne comptent pas : `a41 sw3` trouve `A41-SW-03`, et le dernier mot peut être incomplet
  (`A41-SW-0`). Une adresse peut être un début (`10.1.4.`) ou un sous-réseau (`10.1.4.0/24`).
  La meilleure session est sélectionnée : **Entrée** l'ouvre, **Ctrl+Entrée** ouvre toutes celles
  trouvées côte à côte, **flèche bas** va dans la liste, **Échap** efface.
- **Couleurs** : clic droit sur un dossier → « Folder color… » ; sur une session → « Icon color… »
  (icône et onglet). « Default … color » revient à la couleur par défaut.
- **Étiquettes personnalisées** : clic droit sur une ou plusieurs sessions → « Tag » pour en
  choisir une, ou « New tag… » pour créer la vôtre (nom, texte de l'étiquette, couleur, réglages
  série facultatifs). CISCO et FS sont fournies.
- **Export / import** : clic droit sur un dossier → « Export this folder… » ou « Import into this
  folder… » ; clic droit dans le vide → tout exporter ou importer. Trois niveaux d'export :
  1. noms et adresses seulement (IP / DNS), sans utilisateur ;
  2. avec les utilisateurs et chemins de clé, sans mot de passe ;
  3. avec les mots de passe, chiffrés en AES-256-GCM par un mot de passe d'export (ils
     restent lisibles sur un autre PC, contrairement au chiffrement Windows).

  L'import n'écrase jamais rien : il ajoute les sessions dans le dossier choisi et demande le mot
  de passe d'export si besoin. Par sécurité, il ne réutilise un de vos utilisateurs partagés que
  si le fichier contient le même mot de passe, et il n'importe jamais de session « shell local »
  (elle lancerait un programme sur votre PC).
- **Plusieurs sessions côte à côte**, plusieurs façons :
  1. **glisser-déposer** une session de l'arbre, **un onglet** (tiré vers le bas hors de la barre
     d'onglets) ou **un panneau** (par sa barre de titre) sur un terminal : un aperçu bleu animé,
     comme l'aimantation des fenêtres Windows, montre où il va se placer (moitié gauche, droite,
     haut ou bas du panneau visé ; au centre d'un panneau du même onglet, les deux s'échangent ;
     contre un bord de l'onglet, il prend tout ce côté). Pendant le glisser, rester une demi-seconde
     sur un autre onglet l'affiche ; lâcher un panneau sur la barre d'onglets le remet dans son
     propre onglet. Le terminal déplacé reste connecté ;
  2. sélectionner plusieurs sessions (Ctrl+clic) → « Open N sessions side by side », ou clic droit
     sur un dossier → « Open all side by side » : grille automatique (2 → côte à côte, 4 → 2×2…) ;
  3. en ligne de commande : `FastShell.exe --side-by-side admin@10.0.0.1 admin@10.0.0.2`
     (accepte aussi `telnet hôte`, `rdp hôte`, `"COM3 115200"` et `local`).

  Chaque panneau a sa barre de titre (couleur et nom de la session, □ pour l'agrandir seul dans
  l'onglet, double-clic aussi, × pour le fermer). L'onglet affiche les noms : « sw1 · sw2 (+1) ».
- **Taper dans tous les panneaux** (Window → Type in all panes, Ctrl+Shift+I) : ce que vous tapez
  part vers toutes les sessions de l'onglet, pratique pour envoyer la même commande à plusieurs
  switchs. Un cadre orange et un bandeau dans la barre d'état le signalent.
- **Connexion rapide** : champ en haut du panneau Session. Tapez `admin@10.0.0.1`,
  `switch01:2222`, `telnet 10.0.0.5`, `rdp admin@10.0.0.20` ou `COM3 115200` puis Entrée, sans
  enregistrer de session.
- **Bureau à distance (RDP)** : type de session « Remote desktop (RDP) » (Session → New remote
  desktop, Ctrl+Shift+R, ou le bouton écran de la barre d'outils). Le bureau s'affiche dans un
  onglet, avec le moteur de Bureau à distance de Windows (contrôle `mstscax.dll`, le même que
  mstsc) : utilisateur `DOMAINE\utilisateur` accepté, presse-papiers partagé, le bureau suit la
  taille de l'onglet. Connexion rapide : compression, cache d'images persistant et qualité du
  réseau détectée automatiquement. Clic droit sur l'onglet : se déconnecter / reconnecter, ouvrir
  la même session dans mstsc, ou **Move to a panel** : le bureau quitte l'onglet pour un panneau
  qu'on ancre sur n'importe quel côté ou qu'on détache en fenêtre, comme le Filer (clic droit sur
  le titre du panneau : Move back to a tab). Il faut Qt ActiveQt à la compilation (voir plus bas) ; sans lui, l'onglet
  propose d'ouvrir la session dans mstsc.
- **Icône du système** : chaque session peut afficher le logo de son système (Windows Server,
  Windows, Ubuntu, Debian, Red Hat, CentOS/Rocky/Alma, Linux, serveur, Cisco, FS, Fortinet,
  MikroTik, switch, routeur, pare-feu), dans l'arbre des sessions et sur l'onglet. Choix dans la
  fenêtre de la session (bouton icône à côté du nom) ou par clic droit → System, aussi sur plusieurs sessions à
  la fois. Un petit point de la couleur de la session reste en coin.

## Interface

12 thèmes au choix (View → Theme, changement immédiat) : FastShell Dark (par défaut),
FastShell Violet, FastShell Light, et des classiques de VS Code (Dracula, One Dark Pro, Monokai,
Nord, Tokyo Night, Catppuccin Mocha, GitHub Dark et Light, Solarized Dark). Chacun colore
l'interface et le terminal. **Contrasted edges** (même menu, désactivé par défaut) trace des contours
neutres nets entre les panneaux, les volets et les contrôles. Onglets arrondis reliés au terminal, barre d'outils à icônes (nouvelle
session, onglet local, bureau à distance, coupures, taper partout, puis la vue : zoom −/+, police,
heure et numéros de ligne, panneaux Session / Filer / Outline, plein écran), menus et champs
arrondis, barres de défilement fines, police Segoe UI Variable, et barre de titre Windows
aux couleurs du thème (coins arrondis sous Windows 11).

- **Session** (à droite) : sessions enregistrées rangées dans des dossiers et sous-dossiers.
  Clic droit pour créer, modifier, dupliquer, renommer ou supprimer ; glisser-déposer pour
  ranger ; filtre de recherche. Les shells détectés (PowerShell 7, Windows PowerShell, cmd,
  Git Bash, distributions WSL) apparaissent automatiquement dans « Shell sessions ». Chaque
  session peut avoir une couleur d'onglet. Les mots de passe enregistrés sont chiffrés pour
  votre compte Windows (DPAPI), jamais écrits en clair.
- **Outline** (à droite) : liste des commandes tapées dans l'onglet courant. Clic pour revenir
  à la commande dans l'historique, double-clic pour la relancer.
- **Filer** (à gauche) : explorateur de fichiers. Sur un onglet local, il montre le disque ;
  sur un onglet SSH, il montre le serveur en **SFTP** : téléchargement (double-clic), envoi
  (bouton ou glisser-déposer depuis l'Explorateur), renommer, supprimer, nouveau dossier,
  « cd ici » dans le terminal, et **Edit** (clic droit sur un fichier) pour le modifier.
- **Éditeur intégré** (comme le Bloc-notes) : clic droit → **Edit** dans le Filer, ou menu
  Session → **Edit a file...** (Ctrl+Shift+F) : sur un onglet SSH connecté, on tape le chemin
  sur le serveur (ex. `/etc/freeradius/3.0/clients.conf`) ; sur un onglet local, on choisit le
  fichier. Souris pour placer le curseur et sélectionner, Ctrl+C / X / V et clic droit,
  Ctrl+Z / Ctrl+Y, Ctrl+F (rechercher), F3 / Shift+F3, Ctrl+H (remplacer), Ctrl+G (aller à la
  ligne), **Ctrl+S pour enregistrer**, Ctrl+W pour fermer (demande s'il reste des
  modifications). Les fins de ligne (LF / CRLF) et l'encodage du fichier sont gardés tels quels.
  Le fichier distant est lu et écrit en mémoire par SFTP, jamais copié sur le PC.
  **Fichier protégé** (`/etc/freeradius/...`, comme avec `sudo nano`) : l'éditeur propose de
  l'ouvrir avec **sudo** et demande le mot de passe sudo dans une fenêtre de FastShell, à
  l'ouverture puis à chaque Ctrl+S. Le mot de passe va directement à `sudo` (jamais dans une
  commande, l'historique ou les logs) et n'est pas gardé. L'enregistrement passe par une copie
  privée dans le dossier perso, puis remplace le fichier d'un coup en gardant son propriétaire et
  ses droits, et laisse l'ancienne version en `.bak` à côté (ex. `clients.conf.bak`).
  `FastShell.exe --edit FICHIER` ouvre l'éditeur seul sur un fichier local.
- **Transfer** (en bas) : progression des transferts SFTP, qui apparaît automatiquement.
- **Barre de commandes rapides** (en bas) : boutons qui envoient une commande à l'onglet
  courant. Clic droit pour ajouter, modifier, déplacer ou supprimer.
- **Écran partagé (split)** : chaque onglet peut être coupé en plusieurs terminaux, côte à côte
  ou l'un sous l'autre, autant de fois que voulu (coupures imbriquées). Un trait bleu marque le
  panneau actif ; l'Outline, le Filer et la barre d'état le suivent. « Open in split right / down » (clic droit dans
  l'arbre des sessions) ouvre une session enregistrée à côté de l'onglet courant.
- **Marge** du terminal : heure d'écriture de chaque ligne et numéros de ligne, avec les lignes
  de commande mises en évidence. Les boutons « Time » et « Ln# » en bas à droite (ou le menu
  View) les affichent ou les masquent d'un clic, et le choix est mémorisé.
- Barre d'état : état de la connexion, type de session, position du curseur, taille, heure.
- Tous les panneaux sont déplaçables, détachables et masquables ; la disposition est mémorisée.

## Terminal

- Onglets de terminal local : PowerShell 7, Windows PowerShell ou cmd sous Windows (ConPty),
  `$SHELL` sous Linux et macOS.
- Sessions **SSH**, comme PuTTY : sans utilisateur enregistré, l'onglet s'ouvre et demande
  `login as:` dans le terminal, puis le mot de passe (non affiché), avec 3 essais (« Access
  denied » entre deux). Un utilisateur ou mot de passe enregistré est utilisé tel quel. Aucune
  clé n'est essayée toute seule (ni agent, ni clés de `~/.ssh`, ni `~/.ssh/config`) : seule la clé
  privée choisie dans la session ou l'utilisateur partagé sert. Mot de passe et
  keyboard-interactive, clés d'hôte dans `known_hosts` : un nouvel équipement est accepté sans question
  et sa clé est retenue, une clé qui change ensuite est refusée. Ctrl+C annule la saisie.
- **Deuxième login de la CLI** (FS S3200 en KT-NOS) : après le login SSH, certains switches
  affichent « Press <Enter> to continue », puis redemandent `Username:` et `Password:`. FastShell
  y répond **une seule fois** avec le compte tapé pour le SSH : Entrée, le nom, puis le mot de passe.
  Ce mot de passe reste en mémoire le temps de la connexion. Il n'est jamais écrit sur le disque,
  jamais affiché, jamais transmis à Claude. FastShell ne le fait que dans les 30 premières secondes
  de la session, seulement si `Username:` précède `Password:`, et s'arrête dès que vous tapez quelque
  chose ou qu'un prompt de commande apparaît. Si la CLI refuse, FastShell ne réessaie pas : la main
  est à vous (les FS bloquent le SSH après 5 échecs).
- Compatibilité avec les vieux équipements (switchs, routeurs) : si le serveur ne propose que des
  algorithmes SHA-1/CBC, la connexion est retentée automatiquement avec eux, comme PuTTY ou
  MobaXterm ; l'info est au survol de l'onglet et dans la barre d'état. L'option « Old devices » de la
  session autorise en plus `diffie-hellman-group1-sha1` (faible, jamais activé automatiquement).
- Sessions **Telnet** avec une vraie négociation des options (NAWS, TTYPE, ECHO, SGA, BINARY).
- Sessions **série** (port COM, adaptateur USB-série) pour les consoles de switchs et routeurs :
  vitesse, bits de données, parité, bits de stop, contrôle de flux, option CR LF. Les ports
  présents sont listés dans la boîte de session (bouton « Refresh »). **Ctrl+Pause** (ou Pause)
  envoie un BREAK, comme PuTTY. Un adaptateur débranché est signalé et Entrée relance la connexion.
- **Vitesse série à chaud** (clic droit sur l'onglet → *Serial speed*) : 9600, 19200, 38400, 57600
  ou 115200 sans fermer l'onglet, et *Detect the speed* : FastShell essaie les vitesses courantes
  (Entrée à chaque fois, deux fois pour les consoles à détection automatique comme le Catalyst
  1200) et garde celle qui répond en clair. Ouvrir une session enregistrée sur un port COM **déjà
  ouvert** (ex. « COM4 - FS (115200) » alors que « COM4 - base (9600) » est ouvert) ne donne plus
  « port occupé » : l'onglet existant prend les réglages de la session.
- **Recovery** (clic droit sur l'onglet → *Recovery*) : *Send BREAK*, *Interrupt the boot* (un
  BREAK toutes les 0,5 s pendant 3 min au plus, arrêt dès que `rommon >`, `switch:`, `loader>` ou
  le *Startup Menu* s'affiche : cliquer, puis éteindre et rallumer l'équipement) et
  *Password recovery / factory reset…* : procédures pas à pas (routeurs Cisco ISR, Catalyst
  2960/3560/3750, Catalyst 9000, Catalyst 1200/1300 et CBS, effacement depuis l'IOS). Chaque étape
  montre ses commandes ; « Send this step » les tape une par une (confirmation pour les étapes qui
  effacent ou redémarrent). Les commandes avec `<…>` (mots de passe) ne sont jamais tapées : la
  fenêtre vous laisse la main, puis « Continue this step ». Pour un Catalyst à bouton Mode,
  FastShell attend simplement le prompt `switch:`.
- Émulation xterm : 256 couleurs et true color, gras, italique, souligné, barré, écran
  alternatif (vim, htop, less), zones de défilement, caractères de dessin DEC (tmux, mc),
  caractères larges (CJK, emoji), souris (modes 1000/1002/1003/1006), collage sécurisé
  (bracketed paste), titres de fenêtre, rapports de focus.
- Historique de 20 000 lignes. Copier-coller comme MobaXterm : sélectionner copie tout de suite
  (double-clic = un mot), Ctrl+V ou clic droit colle.

## Claude Code dans FastShell

Claude Code peut lire les consoles ouvertes et y taper des commandes, au lieu de copier-coller
entre les deux. C'est un serveur MCP local intégré à FastShell (HTTP sur `127.0.0.1:47821`
seulement), **désactivé par défaut**.

Le plus simple : **Claude → Connect Claude…** (ou clic sur « Claude » dans la barre d'état). La
fenêtre active Claude et propose les trois façons de l'utiliser, un bouton chacune : Claude Code,
l'app Claude du PC, Claude sur claude.ai.

1. Menu **Claude → Let Claude use the terminals** (coché = actif, retenu au redémarrage).
2. Claude Code : **Connect Claude… → Show the command…** → **Copy command**, puis coller les deux
   commandes une seule fois dans un terminal où Claude Code est installé :
   `claude mcp remove --scope user fastshell` (enlève une ancienne entrée ; ignorer son erreur) puis
   `claude mcp add --scope user fastshell -- "C:\…\FastShell.exe" --mcp-stdio`.
   Relancer Claude Code : `/mcp` doit montrer `fastshell`. FastShell sert lui-même de relais
   (stdio) : aucune clé dans la configuration de Claude, Claude **garde ses outils même quand
   FastShell est fermé** (il reçoit alors la raison : « FastShell is not running », « Claude
   access is off »), et **le premier appel démarre FastShell** s'il est fermé et que l'accès de
   Claude est resté activé.
   L'ancienne méthode HTTP avec clé (`claude mcp add --transport http … --header "Authorization:
   Bearer <clé>"`) reste affichée dans la même fenêtre ; avec elle, FastShell doit être ouvert
   avant Claude Code.
3. Demander à Claude, par exemple : « connecte-toi à A41-SW-03 et configure le VLAN 20 sur Gi0/5 ».

### Comment Claude travaille avec les terminaux

- **`connect`** est l'entrée unique : Claude donne le nom d'une session enregistrée, ou des mots
  qui la trouvent (même recherche que le panneau : `a41 sw3`), ou son IP. FastShell **réutilise**
  l'onglet s'il est déjà ouvert, le **reconnecte** s'il est déconnecté (même onglet, même numéro),
  ou ouvre la session ; puis il se **connecte avec le coffre** si vous avez autorisé un compte pour
  cet équipement, et ne répond qu'une fois le prompt prêt. `names=[…]` fait la même chose pour
  plusieurs équipements, côte à côte, avec une seule confirmation ; `folder="A41"` ou
  `search="10.1.4.0/24"` prend toutes les sessions trouvées (8 au plus). Des mots qui
  correspondent à plusieurs sessions ne sont jamais devinés : Claude reçoit la liste.
- **Beaucoup d'équipements** : sans filtre, `list_saved_sessions` ne déverse pas des centaines de
  lignes : au-delà de 50 il donne les dossiers et leur nombre de sessions, puis Claude cherche
  (`filter`, `folder`). Les résultats sont groupés par dossier, les meilleurs d'abord, avec le
  numéro de session de ceux déjà ouverts. `run_on_sessions` accepte aussi `names`, `folder` ou
  `search` (20 au plus) : il connecte d'abord, puis lance les commandes partout.
- **État de chaque terminal**, lu à l'écran : `ready` (prompt, avec le mode `user`, `privileged`,
  `config` ou `shell`), `busy`, `login`, `password`, `question` (`[confirm]`, `(y/n)`,
  `Destination filename [...]?`), `pager` (`--More--`), `disconnected`. `list_sessions` l'affiche ;
  toute réponse qui ne finit pas sur un prompt se termine par `[state: …]` et **la prochaine étape
  à faire** (`vault_login`, `wait_for_user`, `connect session=N`, répondre à la question avec votre
  accord…), au lieu de laisser Claude deviner ou relire en boucle.
- **Déconnexion** : une attente (`wait_for_user`, `wait_for`, une commande) s'arrête dès que la
  connexion tombe, avec les dernières lignes (« Access denied », « Connection closed »…).
- **Reconnexion automatique** : un panneau fermé par l'équipement (délai d'inactivité, reload…) est
  reconnecté et reconnecté au coffre **avant** la commande suivante (`run_commands`, `send_line`,
  `help`, `send_keys`) ; le résultat commence par `[reconnected: …]`. Jamais au-delà de la limite
  d'échecs de login.
- **Par nom plutôt que par numéro** : partout où un outil demande `session`, Claude peut donner le
  nom de l'appareil, des mots qui le trouvent (`a41 sw3`) ou son IP. FastShell prend l'onglet
  ouvert, sinon il connecte l'appareil d'abord (`[connected: …]`). Les numéros restent les mêmes
  pour une session enregistrée, même après un redémarrage de FastShell ; un numéro inconnu renvoie
  la liste de ce qui est ouvert au lieu d'un simple « Unknown session ».
- **`--More--`** : FastShell passe lui-même les pages d'une commande, même quand le `--More--` est
  collé à la fin d'une ligne (table MAC des FS : `…99A8.3773 --More--`), et le retire de la sortie.
- **Contexte de l'appareil** : `connect` rappelle à Claude l'adresse, le système, le dossier et les
  lignes de ses notes qui parlent de cet appareil (nom ou IP) ; `list_sessions` montre `host=` et `os=`.
- **`enable`, `su`, `sudo`** dans un lot de `run_commands` : si le panneau a un compte du coffre
  autorisé pour Claude, FastShell répond lui-même à l'invite de mot de passe (le mot de passe
  *enable* du compte s'il en a un, sinon celui du login) et le lot continue. Sinon le lot s'arrête
  à l'invite, avec la prochaine étape.
- **Login refusé** : après avoir tapé un compte du coffre, FastShell attend la réponse de
  l'équipement (jusqu'à 25 s : un RADIUS peut être lent). Un refus se reconnaît à « Access
  denied », « % Authentication failed », « % Login invalid », « Login incorrect »…, à une nouvelle
  invite `login as:` / `User Name:` / `Password:`, ou à la connexion qui se ferme. Alors :
  - Claude reçoit `state=login_refused` avec le compte essayé et la consigne de **ne pas
    réessayer** : vous demander de vous connecter (`wait_for_user`) ou de choisir un autre compte ;
  - le refus est **retenu par appareil** dans le coffre (« refusé sur 10.1.4.42 le … ») : `connect`,
    `connect names=[…]`, `run_on_sessions` et `vault_login` ne retapent plus ce compte sur cet
    appareil, même après une reconnexion ou un redémarrage de FastShell. `list_sessions` affiche
    `state=login_refused` et `vault_refused="<date>"` ;
  - le refus s'efface quand le compte réussit sur cet appareil, quand vous changez son mot de
    passe, quand vous le choisissez vous-même dans la fenêtre *Claude wants to log in*, ou par
    clic droit → *Forget the refusals* dans le panneau Vault.
- **Trop d'échecs** : FastShell compte les logins refusés par appareil. Au 3ᵉ en 15 minutes il
  s'arrête (`state=login_blocked`) : plus de login par le coffre ni de reconnexion sur cet appareil
  tant que la fenêtre n'est pas passée (les switches FS bloquent le SSH 5 minutes après 5 échecs).
  Réglable dans le `.ini` / le registre : `claude/maxLoginFailures` (3) et
  `claude/loginFailureMinutes` (15). `list_sessions` montre `failed_logins=N/3`.

Outils donnés à Claude :

| Outil | Rôle |
|---|---|
| `connect` | rejoindre un équipement : réutilise / reconnecte / ouvre, login par le coffre, attend le prompt (voir plus haut) |
| `list_sessions` | consoles ouvertes, avec leur accès, leur **état** et le prompt actuel |
| `read_output` | dernières lignes ; `new_only` = seulement ce que Claude n'a pas encore lu |
| `run_commands` | plusieurs commandes en **un appel et une confirmation**, arrêt à la première erreur. Une commande qui finit par `?` (`lldp ?`) donne l'aide **sans Entrée** puis vide la ligne, comme `help` : l'équipement retape la commande après son aide, et un Entrée l'exécuterait. Si la ligne ne se vide pas, le lot s'arrête |
| `send_line` | une seule commande (même règle pour `?`) |
| `help` | tape `commande ?`, renvoie l'aide de l'équipement puis efface la ligne (Ctrl+U) |
| `send_keys` | touches sans Entrée (Ctrl+C, Tab, flèches…) ; `break` seul = un BREAK série (confirmé) |
| `wait_for_user` | invite de mot de passe, ou action à faire par vous (brancher un câble, taper une commande) : FastShell montre la console, fait clignoter la barre des tâches, et Claude attend vraiment votre réponse (option `until` : texte à attendre) |
| `wait_for` | attend qu'un texte (regex) s'affiche, sans rien taper : fin de démarrage, reload… |
| `serial` | vitesse de la console : `status`, `set` (à chaud) ou `detect` ; `list_sessions` et `read_output` signalent **GARBLED** quand la sortie est illisible |
| `boot_interrupt` | interrompt le démarrage : BREAK (ou Échap, Entrée…) toutes les 0,5 s jusqu'au prompt du bootloader ; **toujours confirmé**, même en *Allow commands* (un équipement en marche s'arrête) |
| `recovery_procedure` | les procédures de récupération / remise à zéro, avec les commandes exactes |
| `list_saved_sessions` | sessions enregistrées, groupées par dossier, recherche par mots / adresse / sous-réseau / système, sessions déjà ouvertes signalées |
| `open_session` | ouvrir une session enregistrée dans un nouvel onglet, sans attendre le login (préférer `connect`) |
| `open_sessions` | ouvrir plusieurs sessions d'un coup (une seule confirmation), côte à côte dans un onglet (préférer `connect names=[…]`) |
| `run_on_sessions` | les mêmes commandes sur plusieurs terminaux **en parallèle**, résultats groupés par terminal (comparer, appliquer partout) ; une seule confirmation pour les panneaux *Ask* ; aussi sur un dossier ou une recherche (`folder`, `search`, `names`) : connecte d'abord |
| `vault_login` | à une invite de login ou de mot de passe (aussi après `enable` / `su` / `sudo`) : FastShell tape le compte autorisé pour ce panneau ; sinon il **vous demande lequel** dans une petite fenêtre (voir Coffre). Claude ne voit jamais rien. Attend la réponse : connecté, ou `state=login_refused` (jamais retenté) ; accepte aussi des mots qui trouvent le compte |
| `vault_accounts` | chercher un compte du coffre (nom, utilisateur, dossier, appareil, adresse, système) : nom, utilisateur, où il sert, autorisé pour Claude ou non, appareils qui l'ont refusé. Jamais de mot de passe |
| `notes` | carnet de Claude, gardé d'une conversation à l'autre : rôles des équipements, topologie, particularités, changements. Lisible et modifiable dans **Claude → Claude's notes…** |

Claude suit une méthode : lire ses notes et l'état des équipements, comparer, proposer un plan
(ordre, retour arrière, jamais couper le lien par lequel il est connecté), appliquer, vérifier
partout, puis noter ce qu'il a appris.

Pour économiser les tokens, les sorties sont compactées : sans les messages de log de la console
(`%LINK-3-UPDOWN`… ; `logs=true` pour les garder), sans la commande répétée, sans les
lignes `!`, sans lignes vides en série, avec le prompt une seule fois par lot, filtrables par une
expression régulière (`filter`, comme `| include`) et coupées au milieu au-delà d'environ
16 000 caractères. Une commande se termine dès que le prompt revient, et les `--More--` sont
passés automatiquement. Le menu **Claude → Let Claude open saved sessions** (activé) permet
d'interdire `open_session` ; sinon, l'ouverture est demandée sauf si les nouveaux panneaux sont
en *Allow commands*.

Sécurité :
- **Accès par panneau** (clic droit sur l'onglet ou le titre du panneau → *Claude access*) :
  *Hidden* (invisible), *Read only*, *Ask before each command* (par défaut : FastShell demande
  avant chaque envoi, avec « Always for this pane ») ou *Allow commands*. Le défaut des nouveaux
  panneaux se règle dans Claude → New panes.
- **Mots de passe** : rien n'est envoyé pendant une invite « Password: » (sauf Ctrl+C/D/Z, Échap
  pour en sortir) : Claude vous demande de le taper. Les valeurs après `password`, `secret`,
  `community`, `key-string`… sont masquées (`********`) dans ce que Claude lit, et une commande
  qui en contient une est refusée.
- Écoute sur 127.0.0.1 uniquement, clé obligatoire (Claude → New connection key pour la changer),
  pages web refusées (en-têtes Origin / Host). Rien n'est journalisé.
- La barre d'état affiche « Claude: on », puis **CLAUDE CONNECTED** quand Claude a agi dans la
  dernière minute.
- **Serveur de fichiers** : l'outil `file_server` permet à Claude de démarrer le serveur TFTP
  (vous confirmez toujours, avec le dossier affiché), de lister les fichiers et de suivre le
  transfert (`wait`). Il ne peut pas l'arrêter pendant un transfert.

### Avec l'app Claude sur le PC

**Claude → Connect the Claude app on this PC…** ajoute FastShell aux outils de l'app Claude
(fichier `%APPDATA%\Claude\claude_desktop_config.json`, ou celui de la version Microsoft Store dans `%LOCALAPPDATA%\Packages\Claude_*\LocalCache\Roaming\Claude` ; une copie `.bak` est gardée). L'app lance
`FastShell.exe --mcp-stdio`, un petit relais vers le FastShell ouvert : aucune clé n'est écrite
dans le fichier de Claude. Quitter complètement l'app Claude (icône près de l'horloge → Quit) et
la relancer. Si FastShell est fermé, l'app garde les outils et le premier appel le démarre (accès
de Claude laissé activé).

### Avec Claude sur claude.ai (cloud)

Pour Claude sur le web ou dans les projets claude.ai, FastShell ouvre un tunnel HTTPS
(cloudflared, gratuit, sans compte Cloudflare) vers son serveur local.

1. Installer cloudflared une fois : `winget install --id Cloudflare.cloudflared`.
2. **Claude → Cloud access for claude.ai** (ou *Connect Claude… → Set up cloud access…*). Après quelques secondes,
   FastShell affiche une adresse `https://….trycloudflare.com/mcp/<secret>` (**Copy address**).
3. Dans claude.ai : **Paramètres → Connecteurs → Ajouter un connecteur personnalisé**, nom
   `FastShell`, coller l'adresse, sans réglage OAuth. Activer le connecteur dans la conversation
   ou le projet.

À savoir :
- L'adresse **est un mot de passe** : la fin (`/mcp/<secret>`) ne change qu'avec
  Claude → New connection key ; le début change à chaque ouverture du tunnel (relance de
  FastShell) : mettre alors à jour l'adresse du connecteur.
- Mêmes règles qu'en local : panneaux partagés seulement, jamais de mot de passe, les panneaux
  *Ask* attendent votre accord sur le PC. Sans le secret exact, le serveur répond « 404 ».
- Le tunnel se ferme avec FastShell ou en décochant l'option ; la barre d'état affiche
  « + cloud » tant qu'il est ouvert.

## Coffre à mots de passe (Vault)

Panneau **Vault** (à côté de *Outline*, ou l'icône clé de la barre d'outils) : une petite liste de comptes (nom,
utilisateur, mot de passe, note), à part des sessions, dans `vault.json` du dossier de données.
Les mots de passe sont chiffrés par Windows (DPAPI), comme ceux des sessions.

- **+** ou clic droit → *Add an account…* pour ajouter ; clic droit → *Edit…*, *Delete*.
- **Un clic sur un compte** quand le terminal demande `login as:` / `Username:` tape
  l'utilisateur, puis le mot de passe dès que `Password:` apparaît. À une invite de mot de passe,
  il tape seulement le mot de passe. Sans invite, rien n'est tapé (message dans la barre d'état).
- **Ctrl+Shift+L** (Session → *Log in with the vault*) : tape le compte lié à la session courante,
  sans ouvrir le panneau. Sans compte lié, le panneau Vault s'affiche pour en choisir un.
- Clic droit → *Copy password* : copié pour 30 secondes, puis le presse-papiers est vidé.
- L'œil dans le champ *Password* (fenêtre *Edit…*) affiche le mot de passe.
- Petites animations : un cadenas s'ouvre sur le terminal quand le coffre tape le mot de passe,
  des confettis saluent chaque nouveau compte, et le coffre vide montre un coffre-fort dont la
  molette tourne au survol (un clic ajoute un compte). View → *Animations* les coupe.
- **Used for** (dans *Edit…*) : cocher les dossiers de sessions (sous-dossiers compris) ou les
  sessions qui utilisent ce compte. Les comptes de la session ouverte passent en tête, en gras.
- **Enable password** (facultatif) : tapé à l'invite qui suit `enable` ou `su` quand il diffère du
  mot de passe de login (enable secret Cisco…). Vide : le mot de passe de login sert aussi là.
- **Claude may log in with this account** : sur les sessions cochées dans *Used for*, `connect`
  se connecte tout seul avec ce compte et répond à `enable` / `su` / `sudo` ; Claude ne voit ni
  l'utilisateur ni le mot de passe. Les comptes autorisés portent la mention [Claude].
- **Sans compte autorisé**, quand Claude appelle `vault_login`, FastShell affiche la fenêtre
  **Claude wants to log in** : vous choisissez le compte (celui lié à la session en premier),
  et *Remember* (« Always for "<session>" » par défaut, ou pour le dossier, ou « Only this time »)
  le lie et l'autorise pour la prochaine fois. **I'll type it myself** : Claude attend que vous
  tapiez (`wait_for_user`).
- FastShell vérifie l'utilisateur demandé : à `admin@hôte's password:` ou `[sudo] password for
  admin:`, il ne tape pas le mot de passe d'un compte dont l'utilisateur est différent.
- Un mot de passe tapé depuis le coffre est remplacé par `********` dans tout ce que Claude lit de
  ce terminal, même si l'équipement le réaffiche.
- **Recherche** : le champ en haut du panneau (et celui de la fenêtre *Claude wants to log in*)
  cherche par mots dans n'importe quel ordre : nom du compte, utilisateur, dossiers liés, et les
  **appareils** qu'il couvre (nom de session, adresse ou préfixe `10.1.4.`, sous-réseau, système
  `fs`, `cisco`…). Ex. `fs a42`, `radius`, `10.0.2.1`. Entrée tape le premier compte trouvé ;
  dans la fenêtre, ↑/↓ choisissent et un double-clic valide. Claude cherche de la même façon avec
  `vault_accounts`.
- **Comptes refusés** : un compte refusé par un appareil porte la mention *[refused: N]* (infobulle :
  lesquels et quand) et, dans la fenêtre de choix, *[refused here on …]*. Voir « Login refusé »
  dans la partie Claude.

## Serveur de fichiers (TFTP / HTTP)

*Session → File server (TFTP / HTTP)...* partage un dossier du PC pour envoyer un fichier à un
équipement, surtout un firmware, sans serveur TFTP externe.

1. Choisir le **dossier** (ex. celui du firmware), l'**interface** (ou toutes), le port TFTP
   (69) et, si besoin, HTTP (8080, lisible aussi dans un navigateur).
2. **Start**. La première fois, Windows demande d'autoriser FastShell dans le pare-feu :
   l'autoriser pour le réseau des équipements.
3. Sur le switch, par exemple :
   - FS S3900 : `copy tftp:s3900.bin flash:Switch.bin`, puis l'adresse du PC à la question ;
   - Cisco / autres : `copy tftp://10.1.4.250/s3900.bin flash:`.
4. La progression s'affiche dans la fenêtre et dans la barre d'état (clic = ouvrir la fenêtre).

Détails : lecture seule par défaut ; *Allow uploads* accepte les envois de l'équipement
(`copy running-config tftp:`) dans de **nouveaux** fichiers seulement, jamais d'écrasement.
Les noms sont confinés au dossier (pas de `..`, de lecteur, de flux `:` ni de nom de
périphérique Windows). Options TFTP blksize / tsize / timeout, et numéros de bloc qui
rebouclent après 65535 (fichiers de plus de 32 Mo en blocs de 512). Si le port 69 est déjà pris
(tftpd64…), fermer l'autre serveur.

## Mode portable

`FastShell.exe --data-dir D:\FastShell-data` garde les sessions et les réglages dans ce dossier
(fichier `.ini` et `sessions.json`) au lieu de `%APPDATA%` et du registre. Pratique sur une clé
USB, ou pour tester sans toucher à ses sessions. Les mots de passe enregistrés restent chiffrés
par Windows (DPAPI) : ils ne se relisent que sur le même compte Windows.

## Mises à jour

Help → Check for updates… compare votre version à la dernière release GitHub. Si une nouvelle
version existe, FastShell la télécharge (HTTPS, seulement depuis les releases du projet), vérifie
son empreinte SHA-256, se ferme, se met à jour et redémarre. La vérification se fait aussi
automatiquement une fois par jour au démarrage (Help → Check for updates automatically pour la
couper). Relancer la commande d'installation fait aussi la mise à jour.

## Raccourcis

| Action | Raccourci |
| --- | --- |
| Nouvel onglet local | Ctrl+Shift+T |
| Nouvelle session (enregistrée ou non) | Ctrl+Shift+N |
| Rechercher une session (Entrée ouvre, Ctrl+Entrée ouvre tout côte à côte) | Ctrl+Shift+P |
| Nouveau bureau à distance (RDP) | Ctrl+Shift+R |
| Dupliquer l'onglet | Ctrl+Shift+D |
| Modifier un fichier (éditeur intégré) | Ctrl+Shift+F |
| Couper à droite / en bas | Ctrl+Shift+E / Ctrl+Shift+O |
| Aller au panneau voisin | Ctrl+Alt+flèches |
| Fermer le panneau actif (ou l'onglet s'il est seul) | Ctrl+Shift+W |
| Taper dans tous les panneaux de l'onglet | Ctrl+Shift+I |
| Onglet suivant / précédent | Ctrl+Tab / Ctrl+Shift+Tab |
| Copier | sélectionner à la souris (copie tout de suite, double-clic = un mot), ou Ctrl+C quand du texte est sélectionné, Ctrl+Shift+C, Ctrl+Inser |
| Coller | Ctrl+V, clic droit, Ctrl+Shift+V ou Shift+Inser |
| Interrompre la commande | Ctrl+C sans sélection |
| BREAK série (ROMMON) | Ctrl+Pause ou Pause |
| Remonter dans l'historique | Shift+PgUp / Shift+PgDn / molette |
| Zoom | Ctrl+= / Ctrl+- |
| Plein écran | Alt+Entrée |

