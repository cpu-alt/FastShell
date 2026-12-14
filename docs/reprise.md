# Reprendre FastShell

Retour à la [présentation](../README.md).

Ce document est pour l'équipe qui reprend FastShell après la fin du mandat de Nathan Witz et
Patrizio Ventura (décembre 2026). Il dit où tout se trouve, comment installer, compiler, modifier
et publier une nouvelle version. Compter une demi-heure pour avoir un poste prêt.

## 1. Où est le projet

| Quoi | Où |
| --- | --- |
| Copie de l'école (à utiliser) | GitLab EMF : `EMF-Informatique/Production/interne/emfnet/fastshell`, à côté des projets `AWX` et `wifi-portal` de l'équipe EMFNet |
| Dépôt d'origine (public) | [github.com/cpu-alt/FastShell](https://github.com/cpu-alt/FastShell), avec les releases 1.0.0 à 1.3.0 |
| Historique complet | dans les deux dépôts (branche `main` et tags `v1.0.0` à `v1.3.0`) |

État au moment de la remise : version **1.3.0** (+ quelques corrections après le tag, voir
`git log v1.3.0..main`), build sans warning, tous les tests verts. Utilisé tous les jours par
l'équipe réseau sur les switches Cisco et FS (SSH, console série, AWX à côté).

## 2. Installer FastShell sur un poste (utilisateur)

Sans compiler, le plus simple :

```powershell
irm https://raw.githubusercontent.com/cpu-alt/FastShell/main/install.ps1 | iex
```

Depuis un paquet `.zip` (fait avec `tools/build.ps1` ou téléchargé d'une release), son `.sha256`
à côté :

```powershell
.\install.ps1 -Package .\package\FastShell-1.3.0-windows-x64.zip
```

Installation dans `%LOCALAPPDATA%\Programs\FastShell`, sans droits administrateur. Sessions et
réglages : `%APPDATA%\EMF NET\FastShell\` (conservés à la mise à jour et à la désinstallation).
Version portable (clé USB) : décompresser le zip et lancer `FastShell.exe --data-dir D:\sessions`.

Mode d'emploi : [guide.md](guide.md).

## 3. Préparer un poste de développement

1. Installer **Git** et **MSYS2** :

   ```powershell
   winget install Git.Git MSYS2.MSYS2
   ```

2. Récupérer le code :

   ```powershell
   git clone https://gitlab.emf-infopro.ch/EMF-Informatique/Production/interne/emfnet/fastshell.git
   ```

3. Tout compiler, tester et empaqueter en une commande (installe aussi les paquets MSYS2
   manquants : gcc, cmake, ninja, Qt 6, libssh, OpenSSL, GoogleTest) :

   ```powershell
   .\tools\build.ps1
   ```

   Résultat : `package\FastShell-<version>-windows-x64.zip` et son `.sha256`. Options :
   `-SkipTests`, `-NoPackage`, `-Clean` (repartir de zéro), `-Install` (installer le paquet
   ensuite), `-Msys2 D:\msys64` si MSYS2 est ailleurs que dans `C:\msys64`.

Le premier build prend quelques minutes (LTO), les suivants ne recompilent que ce qui a changé.
Éditeur conseillé : VS Code ou Qt Creator, en ouvrant le dossier (CMake est reconnu). Les commandes
détaillées, sans le script, sont dans [development.md](development.md).

## 4. Faire une modification

### Où est quoi

| Je veux changer… | Fichiers |
| --- | --- |
| Menus, fenêtre principale, raccourcis | `src/app/MainWindow.cpp` (+ `MainWindow*.cpp` par thème : Claude, coffre, fichiers, recovery) |
| Fenêtre de session (champs SSH, série…) | `src/app/SessionDialog.cpp` |
| Enregistrement des sessions, import/export | `src/app/SessionStore.cpp` (JSON chiffré DPAPI) |
| Profils d'équipement (Cisco, FS…), icônes des systèmes | `src/app/SessionStore.cpp`, `src/app/Icons.h` |
| Couleurs, thèmes | `src/app/Style.cpp` (`style::themes()`, le premier = défaut) |
| Affichage du terminal, souris, copier-coller | `src/app/TerminalView.cpp`, `src/app/KeyMapper.cpp` |
| Séquences d'échappement (couleurs, curseur…) | `src/terminal/VtParser.cpp`, `src/terminal/Screen.cpp` |
| SSH, SFTP, Telnet, série | `src/net/` |
| Procédures de recovery (ROMMON, `switch:`) | `src/app/BootRecovery.cpp` |
| Coffre à mots de passe | `src/app/Vault.cpp`, `src/app/VaultPanel.cpp` |
| Pilotage par Claude Code (MCP) | `src/app/McpProtocol.cpp` (outils et règles), `McpServer.cpp` |
| Vérification des mises à jour | `src/app/UpdateCheck.cpp`, `Updater.cpp` |
| Numéro de version | `CMakeLists.txt` (`VERSION 1.3.0`) |

Les textes de l'interface sont en anglais dans le code, entourés de `tr("…")` ; la doc est en
français.

### Règles à garder

- Le build doit finir **sans aucun warning** (`-Wall -Wextra -Wpedantic`).
- Lancer les tests avant chaque commit (`.\tools\build.ps1 -NoPackage`). Une logique nouvelle
  sans interface (analyse de texte, recherche, sécurité) va dans un fichier à part et reçoit un
  test dans `tests/` (GoogleTest).
- Tester l'application avec une copie portable pour ne pas toucher à ses propres sessions :
  `.\package\FastShell\FastShell.exe --data-dir $env:TEMP\fs-test`.
- Licence : quelques fichiers (core, pty, widgets) viennent d'un projet Apache-2.0. **Garder**
  `LICENSE`, `NOTICE` et les en-têtes « Copyright » de ces fichiers : c'est une obligation légale.
- Les mots de passe ne sont jamais écrits en clair (DPAPI). Ne pas changer ça.
- Le fichier [`CLAUDE.md`](../CLAUDE.md) à la racine contient les choix de conception et les
  pièges déjà rencontrés (ConPty, QSS, glisser-déposer, RDP…). À lire avant une grosse
  modification ; Claude Code le lit tout seul si vous l'utilisez.

### Travailler à plusieurs

Une branche par modification, puis une merge request vers `main` sur le GitLab :

```powershell
git switch -c ma-modification
```

```powershell
git push -u origin ma-modification
```

## 5. Publier une nouvelle version

1. Mettre le nouveau numéro dans `CMakeLists.txt` (`VERSION 1.4.0`), commiter sur `main`.
2. `.\tools\build.ps1 -Clean` : build, tests et paquet propres.
3. Tagger et pousser :

   ```powershell
   git tag v1.4.0
   ```

   ```powershell
   git push origin main v1.4.0
   ```

4. Sur le GitLab : *Deploy → Releases → New release*, choisir le tag `v1.4.0` et joindre le
   `.zip` et le `.sha256` du dossier `package\`. Les postes s'installent ensuite avec
   `install.ps1 -Package` (section 2).

### Les mises à jour automatiques

FastShell vérifie chaque jour les releases du dépôt **GitHub** `cpu-alt/FastShell` (Help → Check
for updates) ; `install.ps1` sans `-Package` télécharge aussi depuis là. Le GitLab de l'école est
interne (connexion obligatoire) : l'application ne peut pas y lire les releases toute seule.

Deux choix :

- **Garder GitHub pour les releases** : créer un dépôt GitHub de l'école (fork), puis remplacer
  `cpu-alt/FastShell` par le nouveau nom à **deux endroits** : `Repository` dans
  `src/app/UpdateCheck.h` et `$Repo` dans `install.ps1` (et les liens du `README.md`). Le
  workflow `.github/workflows/build.yml` compile, teste et publie alors la release tout seul à
  chaque tag `vX.Y.Z` (voir [development.md](development.md)).
- **Rester sur le GitLab seulement** : distribuer le zip à la main (section 5) ; « Check for
  updates » continuera de regarder le dépôt d'origine et ne proposera que ses versions.

La signature du code (SignPath) est liée au dépôt GitHub d'origine : voir
[code-signing.md](code-signing.md). Sans elle, Windows SmartScreen peut avertir au premier
lancement (« Informations complémentaires → Exécuter quand même »).

## 6. Ce qui n'a pas été testé

Bureau à distance sur un vrai serveur RDP (le contrôle se charge), SFTP complet sur un vrai
serveur, la version Linux/macOS (code pty écrit mais jamais compilé), la mise à jour automatique
de bout en bout, et plusieurs interactions à la souris. Bonnes premières tâches pour la suite.

## 7. Contacts

Auteurs : Nathan Witz et Patrizio Ventura (mandat EMFNet 2026). Documentation réseau de l'équipe :
Confluence EMFNET.
