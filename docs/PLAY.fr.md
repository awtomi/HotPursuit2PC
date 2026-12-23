# Jouer

🌐 [English](PLAY.md) · [Español](PLAY.es.md) · [Português (Brasil)](PLAY.pt-BR.md) · **Français** · [Deutsch](PLAY.de.md) · [Italiano](PLAY.it.md)

## Ce qu'il vous faut
- Windows 10 ou 11 en 64 bits et une carte graphique Direct3D 11 (sans elle, le jeu utilise un rendu logiciel bien plus lent).
- Votre propre disque de la version nord-américaine PlayStation 2 (**SLUS-20362**), dans un lecteur DVD ou en image `.iso`.
  Le `.iso` est lu tel quel ; inutile de le monter. Aucun fichier du jeu n'est fourni.
- Environ 4 Go libres, ou environ 8 Go avec les textures HD.

## Téléchargement
Depuis la [dernière version](https://github.com/awtomi/HotPursuit2PC/releases/latest) :
- l'**installateur** (`…-setup.exe`), si la version le propose, qui installe le programme ; ou
- le **zip** (`…-win64.zip`) : extrayez-le où vous voulez et gardez les fichiers ensemble.

Les programmes ne sont pas signés. Si Windows dit avoir protégé votre PC, choisissez **Informations complémentaires**, puis **Exécuter quand même**.

## Premier démarrage
Ouvrez le lanceur (`HotPursuit2Launcher.exe`) et suivez la configuration : langue, disque (lecteur, `.iso` ou dossier),
image, effets et commandes. Le dernier écran demande s'il faut créer les textures HD. Choisissez ensuite **Jouer maintenant**.
En jeu : **F1** paramètres, **F12** capture, **Alt+Entrée** plein écran.

## Sauvegarde
Le jeu garde la progression seulement avec la sauvegarde automatique activée, ou après une sauvegarde manuelle (dans le
jeu : **Options > Save/Load**). La sauvegarde automatique écrase sans demander ; la sauvegarde manuelle demande d'abord, et
PlayStation 2 Édition native demande toujours. Chaque session qui sauvegarde conserve d'abord une copie de la carte telle
qu'elle était (lanceur, page **Sauvegardes**). La sauvegarde et le chargement ont été testés avec les réglages du jeu, pas
avec une carrière de bout en bout : faites des copies de la carte (**Sauvegarder**).

## Mise à jour
Le lanceur signale les nouvelles versions.
- **Installé avec l'installateur :** la mise à jour remplace le programme ; sauvegardes et paramètres restent.
- **Zip :** extrayez le nouveau zip à côté de l'ancien dossier, ouvrez le nouveau lanceur et choisissez de reprendre vos
  sauvegardes, paramètres et disque.

## Désinstallation
- **Installé :** Paramètres Windows > Applications. Vos données restent dans `%LOCALAPPDATA%\HotPursuit2PC` sauf si vous demandez leur suppression.
- **Zip :** supprimez le dossier. Les sauvegardes sont dans son dossier `saves` ; copiez-les d'abord si vous les voulez.

## Aide
Page **À propos** du lanceur : **Copier le diagnostic**, **Envoyer un avis** et **Signaler un problème**. Le guide complet, avec
dépannage et compilation, est [Bien démarrer](GETTING-STARTED.fr.md).
