# FastShell — notes pour Claude

Terminal SSH / Telnet / série / RDP / local (Windows d'abord), en C++20 + Qt 6. Crédits :
Nathan Witz & Patrizio Ventura. Dépôt public : https://github.com/cpu-alt/FastShell.

Quelques composants (core, pty, widgets) dérivent d'un projet Apache-2.0 : **garder** `LICENSE`,
`NOTICE` et les en-têtes « Copyright 2020 WindTerm » des fichiers concernés (obligation légale),
mais ne plus mentionner ce projet ailleurs (UI, README, noms). L'app s'est appelée « EMF Hexa » :
quelques identifiants internes gardent ce nom exprès (format d'export `emfhexa-sessions`, types
MIME glisser-déposer, organisation QSettings `EMF NET`) pour rester compatibles.

L'utilisateur parle français : répondre en français, simplement. Les textes de l'interface
sont en anglais (via `tr()`), le README et la doc sont en français.

**Ne jamais commiter, pousser, créer de tag ni publier de release** : l'utilisateur le fait.
Ne jamais travailler dans un dossier OneDrive.

## Compiler et tester

La chaîne d'outils est MSYS2 UCRT64 (`C:\msys64`), à mettre en tête du PATH dans Bash :

```bash
export PATH=/c/msys64/ucrt64/bin:$PATH
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release   # une seule fois
cmake --build build                                        # doit finir sans warning
./build/tests/fastshell_tests.exe            # terminal, telnet, série, login SSH, sécurité, benchmark
./build/tests/fastshell_session_tests.exe    # sessions, import/export, sécurité appli, mises à jour
```

Depuis PowerShell, `.\tools\build.ps1` fait tout (paquets MSYS2, build, tests, paquet dans `package/`).
Copie de l'école : GitLab `EMF-Informatique/Production/interne/emfnet/fastshell` (voir `docs/reprise.md`).

- Le build doit rester **sans aucun warning** (`-Wall -Wextra -Wpedantic`, dont `-Wbidi-chars`),
  hors le message `lto-wrapper` de LTO.
- Le benchmark de l'analyseur doit rester vers ~100 Mio/s (le test exige seulement > 20).
- Paquets MSYS2 : gcc, cmake, ninja, qt6-base, qt6-serialport, qt6-activeqt (RDP dans les
  onglets, `FASTSHELL_HAVE_AXRDP`, lié en statique), libssh (0.12), openssl, gtest.
- Version : `VERSION` dans `CMakeLists.txt` (1.3.1), injectée dans l'exe (`assets/fastshell.rc.in`).

## Livrer dans `dist/`

`dist/` (hors git) est la version autonome que l'utilisateur lance. Après **chaque build réussi** :
fermer FastShell s'il tourne (ou un ancien EMFHexa.exe), puis :

```bash
bash tools/package.sh build "$SCRATCH/package"     # paquet complet (Qt + libssh + OpenSSL + runtime)
cp -r "$SCRATCH/package/FastShell/." dist/
```

Ne **jamais** créer de `*.old.exe`. Une instance lancée en administrateur ne peut pas être fermée :
demander à l'utilisateur de la fermer.

## Releases, installation, mises à jour

- `.github/workflows/build.yml` : build + tests à chaque push ; un tag `vX.Y.Z` (égal à `VERSION`)
  publie la release avec `FastShell-X.Y.Z-windows-x64.zip` + `.sha256` (via `tools/package.sh`).
- `install.ps1` : `irm https://raw.githubusercontent.com/cpu-alt/FastShell/main/install.ps1 | iex`.
  Options : `-Package zip` (local), `-InstallDir`, `-FilesOnly` (sans raccourci ni registre :
  **toujours** l'utiliser pour tester), `-NoStart`, `-Uninstall`.
- `src/app/UpdateCheck.*` (logique testée) + `Updater.*` (GUI) : vérif. quotidienne, HTTPS,
  liens `github.com/cpu-alt/FastShell/releases/download/` seulement, SHA-256, pas de downgrade.
- Procédure de publication pour l'utilisateur : `docs/development.md`.

## Organisation

```
src/core/      CircularBuffer, ScopeGuard, SpinMutex, Cryptographic (AES-256-GCM), Telnet, Backend
src/terminal/  VtParser (xterm), Screen (grille + historique + modes), CharWidth — sans GUI, testés
src/pty/       ConPty (Windows), UnixPty (écrit, jamais compilé ni testé)
src/net/       SshCommon (connexion+auth partagées), SshBackend, SftpClient, TelnetBackend, SerialBackend,
               FileServer (TFTP + HTTP pour envoyer un firmware, testé)
src/widgets/   ScrollBar, Splitter, PopupWidget
src/app/       MainWindow, TabPage, TerminalView, SessionStore (JSON + DPAPI, import/export),
               SessionPanel, SessionDialog, ManageDialogs, FilerPanel, Panels, Logo.h, Icons.h,
               SessionSearch (recherche de sessions partagée panneau / Claude, testé),
               EditorWindow (éditeur type Bloc-notes, local ou SFTP en mémoire), EditorText (testé),
               Style (QSS, icônes, chevrons générés), Fun (animations), DropPreview, RdpView, TextSafety.h
               (titres, collage, noms de fichiers SFTP), UpdateCheck, Updater, main.cpp,
               McpProtocol (Claude Code : outils MCP, état des terminaux, connect, règles mots de
               passe, HTTP, réponses hors ligne ; testé),
               McpServer (127.0.0.1), MainWindowClaude (menu Claude, accès par panneau, cloud,
               app Claude), CloudTunnel (cloudflared), McpStdioBridge (`--mcp-stdio`, testé),
               Vault (coffre, testé) + VaultPanel + MainWindowVault (clic = login),
               FileServerDialog + MainWindowFiles (Session → File server, outil MCP file_server)
               BootRecovery (procédures de recovery + BootInterrupter, testé), RecoveryDialog +
               MainWindowRecovery (clic droit → Recovery, Ctrl+Pause = BREAK, outils MCP boot_interrupt
               et recovery_procedure), SerialTools (lisibilité d'une sortie, BaudDetector : vitesse série
               détectée, testé ; menu Serial speed, outil MCP serial, onglet COM réutilisé)
tests/         GoogleTest (dont test_security, test_app_security, test_update, test_ssh_login)
tools/         package.sh (paquet de release), build.ps1 (tout en une commande depuis PowerShell),
               make_icon.cpp (assets/fastshell.ico + docs/logo.png)
docs/          guide.md, development.md, reprise.md (passation à l'école, GitLab EMF),
               security-audit.md, screenshot.png
```

Données utilisateur : `%APPDATA%\EMF NET\FastShell\sessions.json` (+ QSettings sous
`HKCU\Software\EMF NET\FastShell`). `main.cpp` reprend une fois les données d'`EMF NET\EMFHexa`.
**Mode portable** : `FastShell.exe --data-dir DOSSIER` (sessions + `.ini` dans ce dossier).

## Choix voulus par l'utilisateur

- **Login SSH comme MobaXterm / PuTTY** : jamais de clé automatique (pas d'agent, pas de
  `~/.ssh`, pas de `~/.ssh/config`) ; seule la clé choisie dans la session ou l'utilisateur
  partagé sert. Sans utilisateur/mot de passe, `login as:` puis `user@host's password:` **dans le
  terminal** (`SshBackend::readLine`), 3 essais, « Access denied ». Pas de dialogue pour le login.
  Le SFTP (Filer) attend la fin du login (`SshBackend::isLoggedIn`) et réutilise ce login.
- **Vieux équipements** : repli SHA-1/CBC automatique, info dans l'infobulle de l'onglet et la
  barre d'état (pas de ligne jaune dans le terminal) ; Filer sans SFTP : « Pas de SFTP sur cet appareil ».
- **Copier-coller** : sélectionner copie, Ctrl+V / clic droit collent, Ctrl+C copie s'il y a une
  sélection. Collage multi-lignes : confirmation (désactivable, menu Edit).
- **Icône du système** par session (`SessionInfo::os`, `icons::systems()`), bouton à côté du nom.
- **Fenêtre de session compacte** : champs liés sur une même ligne (`SessionDialog::line`).
- **Profils d'équipement** : Cisco = 9600 8N1, FS = 115200 8N1, sans contrôle de flux ; ils ne
  touchent qu'au **série**. Retour arrière = DEL ; bascule ^H par onglet (clic droit).
- **Mots de passe** : jamais en clair (DPAPI) ; export AES-256-GCM, PBKDF2 600 000 itérations.
- **Thèmes** : `style::themes()` (Style.cpp, 12 thèmes, le premier = défaut), choisis dans View → Theme
  et appliqués en direct (`style::Notifier::changed` : terminaux, icônes, barres de titre) ; option
  « Glowing edges » (liseré d'accent). Réglages `appearance/theme` et `appearance/glow`. Utiliser
  `style::current()` au lieu de couleurs en dur.
- **Clé d'hôte SSH** : nouvel équipement accepté sans question (clé retenue) ; clé changée refusée.
- **Claude Code** (menu Claude) : serveur MCP HTTP sur 127.0.0.1:47821, désactivé par défaut,
  clé Bearer, accès par panneau (Hidden / Read only / Ask / Full), jamais d'envoi pendant une
  invite de mot de passe, secrets masqués. Commande conseillée : le relais stdio
  (`claude mcp add --scope user fastshell -- FastShell.exe --mcp-stdio`) ; la commande HTTP + clé
  reste proposée. Tester avec sa propre instance portable (`claude/port` différent dans le `.ini`).
- **Refonte Claude ↔ terminaux (1.3)** : `connect` = entrée unique (nom, partie unique du nom ou
  IP → réutilise l'onglet, `TerminalView::restart()` s'il est déconnecté, sinon ouvre ; login coffre
  si autorisé ; attend le prompt : `Protocol::settleLogin`). `mcp::terminalStatus` lit l'état
  (ready/busy/login/password/question/pager/disconnected) ; `nextStep()` donne la prochaine étape,
  ajoutée en `[state: …]` aux sorties qui ne finissent pas sur un prompt. Les attentes s'arrêtent
  à la déconnexion (`Host::isRunning`). `enable`/`su`/`sudo` dans `run_commands` : réponse par le
  coffre si le panneau a un compte autorisé. Panneau *Ask* déjà ouvert : `connect` ne tape pas le
  coffre sans confirmation (il renvoie vers `vault_login`, qui demande).
- **Beaucoup de sessions** : `search::score/rank/pick` (`SessionSearch`) sert au champ *Search* du
  panneau (Entrée = meilleure, Ctrl+Entrée = toutes côte à côte, Ctrl+Shift+P y va) et à Claude :
  mots dans n'importe quel ordre (nom, dossier, hôte, système `os` + étiquette, type), séparateurs
  et zéros ignorés, dernier mot incomplet, adresse en préfixe ou CIDR. `connect` et
  `run_on_sessions` passent par `Protocol::connectMany` (`name`/`names`/`folder`/`search`, 8 au
  plus pour connect, 20 pour run_on_sessions, côte à côte seulement jusqu'à 8). Ex-æquo = jamais
  deviné. `list_saved_sessions` (`listSaved`) : sans filtre et plus de `limit` (50) → dossiers +
  nombres ; sinon groupé par dossier, sessions ouvertes signalées. `SavedSession::os` vient de
  `SessionInfo::os`.
- **Relais stdio** (`McpStdioBridge`) : si FastShell ne répond pas, il sert lui-même `initialize` et
  `tools/list` (`mcp::offlineReply`) et chaque appel renvoie la raison ; au premier `tools/call`,
  si `claude/enabled`, il démarre FastShell (mêmes `--data-dir`, entrées/sorties **nulles**) et
  attend 20 s. Il relit la clé après un 401.
- **Claude dans le cloud** : Claude → *Let Claude on claude.ai use the terminals* lance
  `cloudflared tunnel --url http://127.0.0.1:PORT --http-host-header 127.0.0.1:PORT` (quick
  tunnel, sans compte) ; seul `/mcp/<claude/remoteSecret>` répond sans clé Bearer (connecteur
  personnalisé claude.ai). **App Claude locale** : `FastShell.exe --mcp-stdio` (relais stdio →
  HTTP local), ajouté à `%APPDATA%\Claude\claude_desktop_config.json` (et/ou `%LOCALAPPDATA%\Packages\Claude_*\LocalCache\Roaming\Claude\` pour l'app du Store, MSIX) par le menu Claude.
  Tester le tunnel avec un faux `cloudflared` dans le PATH qui affiche une adresse.
- **Coffre (Vault)** : `vault.json` (DPAPI), panneau à droite ; un clic tape l'utilisateur à
  `login as:` / `Username:` puis le mot de passe à `Password:` (`vault::promptKind`). Comptes liés
  à des dossiers / sessions (`Store::forSession` : lien direct, puis dossier le plus profond).
  Case « Claude may log in » → `connect` / `vault_login` tapent le compte : Claude ne voit rien.
  Sans compte autorisé, `vault_login` ouvre **Claude wants to log in** (`askVaultAccount` : choix du
  compte + « Remember » qui lie et autorise). Mot de passe *enable* facultatif par compte
  (`protectedEnable`, clé `enable` du JSON ; `vault::wantsEnable` = invite après `enable`/`su`).
  `vault::promptUser` : jamais le mot de passe d'un autre utilisateur que celui nommé par l'invite.
  Les mots de passe tapés sont masqués dans ce que Claude lit (`maskVaultPasswords`). Ctrl+Shift+L =
  compte lié à la session courante.
  **Logins refusés** : après un compte tapé pour Claude (`connect`, `vault_login`), `Protocol::watchLogin`
  suit la réponse (`mcp::loginResult` : message de refus, invite redemandée ou connexion fermée = refus ;
  prompt = accepté ; 25 s au plus). Refus → `Host::loginRefused` (retenu par appareil dans `Entry::refused`,
  clé `mcp::deviceKey` = hôte / COM ; effacé par un succès, un nouveau mot de passe, un choix de
  l'utilisateur ou *Forget the refusals*) et `state=login_refused` ; `SessionInfo::vaultRefused` empêche de
  le retaper. Compteur par appareil en mémoire : `maxLoginFailures` (3) en `loginFailureWindowMs` (15 min)
  → `state=login_blocked`, ni login ni reconnexion (`claude/maxLoginFailures`, `claude/loginFailureMinutes`).
  Recherche de comptes : `vault::find` (panneau, fenêtre *Claude wants to log in*) et l'outil MCP
  `vault_accounts` (jamais de secret).
  **Test de bout en bout (Windows)** : dossier portable dans le scratchpad avec `sessions.json`
  (session `local` qui lance `powershell -File fakedev.ps1` : `login as:`, `password:`, `enable`),
  `vault.json` (mots de passe DPAPI faits en PowerShell :
  `[Security.Cryptography.ProtectedData]::Protect(UTF8, $null, 'CurrentUser')` en base64, sans
  BOM dans les JSON) et `EMF NET/FastShell.ini` (`[claude] enabled=true, port=47891, token=…,
  defaultAccess=full`). Envoyer les lignes JSON-RPC au relais **depuis Bash** :
  `printf … | FastShell.exe --mcp-stdio --data-dir D` (un tube PowerShell vers l'exe GUI ne rend
  rien). Le relais démarre l'instance ; la fermer ensuite par son PID (ligne de commande avec
  `scratchpad`). Capture d'une fenêtre : `EnumWindows` sur le début du titre (Qt ajoute
  « - FastShell »), puis `PrintWindow`.
- **Animations** (`Fun.*`) : cadenas qui s'ouvre (`fun::unlock`), confettis (`fun::confetti`),
  porte de coffre-fort dessinée (`fun::paintVaultDoor`), en surcouche transparente à la souris ;
  View → Animations (`appearance/animations`). Couleurs via `style::current()`.
- **Claude multi-terminaux** : `open_sessions` (côte à côte), `run_on_sessions` (parallèle, une
  confirmation via `Host::approveMany`), `notes` (`claude-notes.txt` du dossier de données,
  menu Claude → Claude's notes). Méthode de travail dans `instructions()` (McpProtocol.cpp).
- **RDP** : déplaçable dans un panneau (clic droit sur l'onglet → Move to a panel).
- **Logo** : hexagone en tuile 3D avec `>` et curseur. Après modification de `Logo.h`, relancer
  `tools/make_icon assets/fastshell.ico docs/logo.png`.

## Pièges rencontrés

- **Échappements** : `sed`/`perl` sur du C++ ont cassé `\n`, `\x1b`, `${PROJECT_SOURCE_DIR}` ; et
  l'outil Write a transformé `\u202E` en vrai caractère invisible (→ warning `-Wbidi-chars`).
  Pour les caractères spéciaux, écrire `QChar(0x202E)` ; vérifier avec `grep`/`cat -A`.
- **ConPty et tailles transitoires** : `TerminalView` ignore les tailles < 10×3 et n'envoie la
  taille au shell qu'après 60 ms. Les nouveaux panneaux démarrent via `QTimer::singleShot(0, ...)`.
- **Focus après reparentage** dans un QSplitter : redonner le focus après la mise en page.
- **Glisser-déposer des panneaux** : c'est `TabPage` qui reçoit les dépôts ; toujours accepter
  le DragEnter. **QTreeWidget en InternalMove** : dépôt externe en `CopyAction`.
- **QSS** : les sous-contrôles (flèches de combo/spinbox, défilement des onglets) doivent être
  stylés explicitement, sinon Qt dessine des blocs carrés qui dépassent des coins arrondis.
- **Historique** : anneau arrondi à la puissance de 2 supérieure (100 → 128 lignes).
- **Écran en anneau** (`Screen::m_ring`) : un défilement de tout l'écran déplace un décalage ;
  toujours passer par `row(r)` / `ringIndex()`, et appeler `normalizeRing()` avant de modifier
  le vecteur de lignes (resize, écran alternatif, insert/delete lines, zone de défilement).
  Recycler les lignes de l'historique (swap) a été **plus lent** (mémoire froide) : abandonné.
- **Contrôle RDP (ActiveX)** : ses événements (OnConnected, OnDisconnected...) n'arrivent jamais à Qt ;
  `RdpView::pollState` lit la propriété `Connected` toutes les 500 ms. Le contrôle doit être visible
  pendant la connexion (sinon ses fenêtres d'identifiants / certificat restent cachées).
  Ne jamais tester sur les vrais serveurs de l'utilisateur (identifiants Windows enregistrés =
  connexion réelle) : utiliser `rdp 192.0.2.1` (adresse de test injoignable).
- **Windows PowerShell 5.1** ignore les touches tapées avant la fin de son chargement.
- **ConPty et entrées/sorties redirigées** : sans `STARTF_USESTDHANDLES` (poignées nulles), un
  shell lancé par FastShell prenait les stdin/stdout de FastShell quand ceux-ci étaient redirigés
  (FastShell démarré par le relais stdio) : il lisait le JSON-RPC de Claude au lieu du terminal.
- **Éditer du C++ par script** : un remplacement passé dans un gabarit JavaScript (`\`...\``) a
  mangé les `\` des expressions régulières (`\s` → `s`). Utiliser l'outil Edit ou un fichier de
  remplacement lu tel quel, puis vérifier les `\` avec `grep`.

## Tester l'interface sans gêner l'utilisateur

**Ne pas simuler de touches** (elles partent vers la fenêtre au premier plan). Préférer :

- sa propre instance en **mode portable** (`--data-dir` dans le scratchpad) pour ne jamais toucher
  aux sessions et réglages de l'utilisateur, avec des cibles en ligne de commande
  (`--side-by-side local local`, `admin@10.0.0.1`, `"rdp hôte"`) ;
- une capture par `PrintWindow` de **sa propre** instance (`SetProcessDPIAware()`), puis la fermer
  par son PID. `QDir::homePath()` ignore `USERPROFILE` : le Filer montre le vrai dossier perso
  (le recadrer avant toute capture publique) ;
- pour une boîte de dialogue seule : un petit programme dans le scratchpad qui la crée en
  `QStandardPaths::setTestModeEnabled(true)` et l'enregistre avec `grab()`.

## Non testé à ce jour

Bureau à distance sur un vrai serveur RDP (le contrôle se charge), SFTP complet sur un vrai
serveur, port série réel, UnixPty, la mise à jour automatique de bout en bout (aucune release
publiée), le workflow GitHub Actions (jamais exécuté), et plusieurs interactions souris. Le dire
quand c'est pertinent.
