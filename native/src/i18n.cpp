// Languages of the port's own text (ADR 0017). See i18n.h. Columns: English, Spanish, Portuguese (Brazil), French,
// German, Italian. Placeholders {0}, {1}, ... stay as they are. Add a row for every new English string shown to players.
#include "i18n.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace i18n {
namespace {

struct Row {
  const wchar_t* t[kLangCount];
};

const Row kRows[] = {
    // ---- pages and navigation ----
    {L"Play", L"Jugar", L"Jogar", L"Jouer", L"Spielen", L"Gioca"},
    {L"Settings", L"Ajustes", L"Configurações", L"Paramètres", L"Einstellungen", L"Impostazioni"},
    {L"Controls", L"Controles", L"Controles", L"Commandes", L"Steuerung", L"Comandi"},
    {L"Memory Card", L"Tarjeta de memoria", L"Cartão de memória", L"Carte mémoire", L"Memory Card", L"Memory card"},
    {L"Screenshots", L"Capturas", L"Capturas de tela", L"Captures d'écran", L"Screenshots", L"Screenshot"},
    {L"Disc & Setup", L"Disco e instalación", L"Disco e instalação", L"Disque et installation", L"Disc & Einrichtung", L"Disco e installazione"},
    {L"About", L"Acerca de", L"Sobre", L"À propos", L"Info", L"Informazioni"},
    {L"Setup", L"Instalación", L"Instalação", L"Installation", L"Einrichtung", L"Installazione"},
    {L"Choose", L"Elegir", L"Selecionar", L"Choisir", L"Auswählen", L"Seleziona"},
    {L"Go back", L"Atrás", L"Voltar", L"Retour", L"Zurück", L"Indietro"},
    {L"Change", L"Cambiar", L"Alterar", L"Modifier", L"Ändern", L"Cambia"},
    {L"Pages", L"Páginas", L"Páginas", L"Pages", L"Seiten", L"Pagine"},
    // ---- ticker ----
    {L"Your disc is only read. Nothing is downloaded and nothing leaves this PC.",
     L"Tu disco solo se lee. No se descarga nada y nada sale de este PC.",
     L"Seu disco só é lido. Nada é baixado e nada sai deste PC.",
     L"Votre disque est seulement lu. Rien n'est téléchargé et rien ne quitte ce PC.",
     L"Deine Disc wird nur gelesen. Nichts wird heruntergeladen, nichts verlässt diesen PC.",
     L"Il tuo disco viene solo letto. Non si scarica nulla e nulla lascia questo PC."},
    {L"Checking the game files...", L"Comprobando los archivos del juego...", L"Verificando os arquivos do jogo...",
     L"Vérification des fichiers du jeu...", L"Spieldateien werden geprüft...", L"Controllo dei file del gioco..."},
    {L"The game needs preparing (about a minute) - press Play.", L"Hay que preparar el juego (un minuto aprox.): pulsa Jugar.",
     L"O jogo precisa ser preparado (cerca de um minuto): aperte Jogar.", L"Le jeu doit être préparé (environ une minute) : appuyez sur Jouer.",
     L"Das Spiel muss vorbereitet werden (etwa eine Minute) – drück auf Spielen.", L"Il gioco va preparato (circa un minuto): premi Gioca."},
    {L"Ready to race! In the game: F1 settings, F12 screenshot, Alt+Enter full screen.",
     L"¡Listo para correr! En el juego: F1 ajustes, F12 captura, Alt+Intro pantalla completa.",
     L"Pronto para correr! No jogo: F1 configurações, F12 captura, Alt+Enter tela cheia.",
     L"Prêt à courir ! En jeu : F1 paramètres, F12 capture, Alt+Entrée plein écran.",
     L"Bereit zum Rennen! Im Spiel: F1 Einstellungen, F12 Screenshot, Alt+Enter Vollbild.",
     L"Pronto a correre! In gioco: F1 impostazioni, F12 screenshot, Alt+Invio schermo intero."},
    {L"Select a box and press a key or button for it. Esc cancels, Delete clears a key.",
     L"Elige una casilla y pulsa una tecla o botón. Esc cancela, Supr borra una tecla.",
     L"Escolha uma caixa e aperte uma tecla ou botão. Esc cancela, Delete apaga uma tecla.",
     L"Choisissez une case et appuyez sur une touche ou un bouton. Échap annule, Suppr efface une touche.",
     L"Wähle ein Feld und drück eine Taste oder einen Knopf. Esc bricht ab, Entf löscht eine Taste.",
     L"Scegli una casella e premi un tasto o un pulsante. Esc annulla, Canc cancella un tasto."},
    // ---- toasts ----
    {L"Now using your custom controller layout - Restore Defaults goes back",
     L"Ahora usas tu esquema de mando personalizado; «Restaurar» vuelve al original",
     L"Agora você usa seu layout de controle personalizado; \"Restaurar\" volta ao padrão",
     L"Disposition manette personnalisée active – « Rétablir » revient à l'original",
     L"Jetzt mit deiner eigenen Controller-Belegung – „Zurücksetzen“ stellt den Standard wieder her",
     L"Ora usi la tua configurazione del controller – «Ripristina» torna a quella originale"},
    {L"Now using your custom keyboard layout - Restore Defaults goes back",
     L"Ahora usas tu esquema de teclado personalizado; «Restaurar» vuelve al original",
     L"Agora você usa seu layout de teclado personalizado; \"Restaurar\" volta ao padrão",
     L"Disposition clavier personnalisée active – « Rétablir » revient à l'original",
     L"Jetzt mit deiner eigenen Tastaturbelegung – „Zurücksetzen“ stellt den Standard wieder her",
     L"Ora usi la tua configurazione della tastiera – «Ripristina» torna a quella originale"},
    {L"Modern: A accelerates only in the menus; in a race the right trigger is the throttle.",
     L"Moderno: A acelera solo en los menús; en carrera el acelerador es el gatillo derecho.",
     L"Moderno: A acelera só nos menus; na corrida o acelerador é o gatilho direito.",
     L"Moderne : A n'accélère que dans les menus ; en course, l'accélérateur est la gâchette droite.",
     L"Modern: A beschleunigt nur in den Menüs; im Rennen ist der rechte Trigger das Gas.",
     L"Moderna: A accelera solo nei menu; in gara l'acceleratore è il grilletto destro."},
    {L"Keyboard back to the default layout (your custom one is kept)",
     L"Teclado de vuelta al esquema original (el tuyo se guarda)", L"Teclado de volta ao layout padrão (o seu fica guardado)",
     L"Clavier revenu à la disposition d'origine (la vôtre est conservée)", L"Tastatur wieder auf Standard (deine Belegung bleibt gespeichert)",
     L"Tastiera tornata alla configurazione originale (la tua resta salvata)"},
    {L"Controller back to the Classic layout (your custom one is kept)",
     L"Mando de vuelta al esquema Clásico (el tuyo se guarda)", L"Controle de volta ao layout Clássico (o seu fica guardado)",
     L"Manette revenue à la disposition Classique (la vôtre est conservée)", L"Controller wieder auf Klassisch (deine Belegung bleibt gespeichert)",
     L"Controller tornato alla configurazione Classica (la tua resta salvata)"},
    {L"Settings reset (picture quality as recommended for your screen)",
     L"Ajustes restablecidos (calidad de imagen recomendada para tu pantalla)",
     L"Configurações restauradas (qualidade de imagem recomendada para sua tela)",
     L"Paramètres réinitialisés (qualité d'image recommandée pour votre écran)",
     L"Einstellungen zurückgesetzt (Bildqualität wie für deinen Bildschirm empfohlen)",
     L"Impostazioni ripristinate (qualità d'immagine consigliata per il tuo schermo)"},
    {L"Shortcut \"Hot Pursuit 2 (PC)\" placed on the desktop", L"Acceso directo «Hot Pursuit 2 (PC)» creado en el escritorio",
     L"Atalho \"Hot Pursuit 2 (PC)\" criado na área de trabalho", L"Raccourci « Hot Pursuit 2 (PC) » créé sur le bureau",
     L"Verknüpfung „Hot Pursuit 2 (PC)“ auf dem Desktop erstellt", L"Collegamento «Hot Pursuit 2 (PC)» creato sul desktop"},
    {L"The shortcut could not be made", L"No se pudo crear el acceso directo", L"Não foi possível criar o atalho",
     L"Le raccourci n'a pas pu être créé", L"Die Verknüpfung konnte nicht erstellt werden", L"Impossibile creare il collegamento"},
    {L"All files match the original disc", L"Todos los archivos coinciden con el disco original", L"Todos os arquivos batem com o disco original",
     L"Tous les fichiers correspondent au disque d'origine", L"Alle Dateien stimmen mit der Original-Disc überein",
     L"Tutti i file corrispondono al disco originale"},
    {L"The game is prepared", L"El juego está preparado", L"O jogo está preparado", L"Le jeu est prêt", L"Das Spiel ist vorbereitet",
     L"Il gioco è pronto"},
    // ---- Play page ----
    {L"Preparing...", L"Preparando...", L"Preparando...", L"Préparation...", L"Wird vorbereitet...", L"Preparazione..."},
    {L"Prepare & Play", L"Preparar y jugar", L"Preparar e jogar", L"Préparer et jouer", L"Vorbereiten & spielen", L"Prepara e gioca"},
    {L"Game Folder", L"Carpeta del juego", L"Pasta do jogo", L"Dossier du jeu", L"Spielordner", L"Cartella del gioco"},
    {L"Last played {0}  ·  {1} behind the wheel", L"Última partida {0}  ·  {1} al volante", L"Última partida {0}  ·  {1} ao volante",
     L"Dernière partie {0}  ·  {1} au volant", L"Zuletzt gespielt {0}  ·  {1} am Steuer", L"Ultima partita {0}  ·  {1} al volante"},
    {L"Not played yet - have a good race!", L"Aún sin jugar: ¡buena carrera!", L"Ainda não jogado – boa corrida!",
     L"Pas encore joué – bonne course !", L"Noch nicht gespielt – gutes Rennen!", L"Non ancora giocato – buona corsa!"},
    {L"Status", L"Estado", L"Status", L"État", L"Status", L"Stato"},
    {L"Disc checked", L"Disco comprobado", L"Disco verificado", L"Disque vérifié", L"Disc geprüft", L"Disco verificato"},
    {L"Disc found", L"Disco encontrado", L"Disco encontrado", L"Disque trouvé", L"Disc gefunden", L"Disco trovato"},
    {L"Game prepared", L"Juego preparado", L"Jogo preparado", L"Jeu prêt", L"Spiel vorbereitet", L"Gioco pronto"},
    {L"Checking the game...", L"Comprobando el juego...", L"Verificando o jogo...", L"Vérification du jeu...", L"Spiel wird geprüft...",
     L"Controllo del gioco..."},
    {L"Not prepared yet", L"Aún sin preparar", L"Ainda não preparado", L"Pas encore préparé", L"Noch nicht vorbereitet", L"Non ancora preparato"},
    {L"New version: prepare again", L"Nueva versión: preparar de nuevo", L"Nova versão: preparar de novo", L"Nouvelle version : préparer à nouveau",
     L"Neue Version: neu vorbereiten", L"Nuova versione: prepara di nuovo"},
    {L"Something went wrong", L"Algo salió mal", L"Algo deu errado", L"Un problème est survenu", L"Etwas ist schiefgelaufen", L"Qualcosa è andato storto"},
    {L"Open Log", L"Abrir registro", L"Abrir log", L"Ouvrir le journal", L"Log öffnen", L"Apri log"},
    {L"Report a Problem", L"Informar de un problema", L"Relatar um problema", L"Signaler un problème", L"Problem melden", L"Segnala un problema"},
    {L"In the game", L"En el juego", L"No jogo", L"En jeu", L"Im Spiel", L"In gioco"},
    {L"Settings and Quit game", L"Ajustes y salir del juego", L"Configurações e sair do jogo", L"Paramètres et quitter le jeu",
     L"Einstellungen und Spiel beenden", L"Impostazioni ed esci dal gioco"},
    {L"Screenshot", L"Captura", L"Captura de tela", L"Capture d'écran", L"Screenshot", L"Screenshot"},
    {L"Full screen", L"Pantalla completa", L"Tela cheia", L"Plein écran", L"Vollbild", L"Schermo intero"},
    {L"Settings (controller)", L"Ajustes (mando)", L"Configurações (controle)", L"Paramètres (manette)", L"Einstellungen (Controller)",
     L"Impostazioni (controller)"},
    {L"The game stopped: {0}", L"El juego se detuvo: {0}", L"O jogo parou: {0}", L"Le jeu s'est arrêté : {0}", L"Das Spiel wurde beendet: {0}",
     L"Il gioco si è fermato: {0}"},
    // ---- Settings page ----
    {L"Picture", L"Imagen", L"Imagem", L"Image", L"Bild", L"Immagine"},
    {L"Launcher", L"Launcher", L"Launcher", L"Lanceur", L"Launcher", L"Launcher"},
    {L"General", L"General", L"Geral", L"Général", L"Allgemein", L"Generale"},
    {L"Picture Quality", L"Calidad de imagen", L"Qualidade de imagem", L"Qualité d'image", L"Bildqualität", L"Qualità immagine"},
    {L"After the Game Closes", L"Al cerrar el juego", L"Ao fechar o jogo", L"À la fermeture du jeu", L"Nach dem Spiel", L"Alla chiusura del gioco"},
    {L"Close the launcher", L"Cerrar el launcher", L"Fechar o launcher", L"Fermer le lanceur", L"Launcher schließen", L"Chiudi il launcher"},
    {L"Show the launcher", L"Mostrar el launcher", L"Mostrar o launcher", L"Afficher le lanceur", L"Launcher anzeigen", L"Mostra il launcher"},
    {L"Recommended", L"Recomendado", L"Recomendado", L"Recommandé", L"Empfohlen", L"Consigliato"},
    {L"Reset to Defaults", L"Restablecer", L"Restaurar padrão", L"Réinitialiser", L"Zurücksetzen", L"Ripristina"},
    {L"Recommended: {0}.", L"Recomendado: {0}.", L"Recomendado: {0}.", L"Recommandé : {0}.", L"Empfohlen: {0}.", L"Consigliato: {0}."},
    {L"{0} for your {1} × {2} screen", L"{0} para tu pantalla de {1} × {2}", L"{0} para sua tela de {1} × {2}",
     L"{0} pour votre écran {1} × {2}", L"{0} für deinen Bildschirm mit {1} × {2}", L"{0} per il tuo schermo {1} × {2}"},
    {L"Pick a setting to see what it does.", L"Elige un ajuste para ver qué hace.", L"Escolha uma opção para ver o que ela faz.",
     L"Choisissez un paramètre pour voir ce qu'il fait.", L"Wähle eine Einstellung, um zu sehen, was sie tut.",
     L"Scegli un'impostazione per vedere cosa fa."},
    {L"Saved in hp2native.ini in the game folder. In the game, F1 changes them while you play.",
     L"Se guardan en hp2native.ini, en la carpeta del juego. En el juego, F1 los cambia mientras juegas.",
     L"Ficam salvas em hp2native.ini, na pasta do jogo. No jogo, F1 altera tudo enquanto você joga.",
     L"Enregistrés dans hp2native.ini, dans le dossier du jeu. En jeu, F1 les modifie pendant que vous jouez.",
     L"Gespeichert in hp2native.ini im Spielordner. Im Spiel änderst du sie mit F1 während des Spielens.",
     L"Salvate in hp2native.ini nella cartella del gioco. In gioco, F1 le cambia mentre giochi."},
    {L"Renders the game at a multiple of the PS2's resolution and averages it down to your screen (supersampling): "
     L"higher is sharper and smoother, and needs a faster graphics card. If the game stutters, choose a lower one.",
     L"Dibuja el juego a un múltiplo de la resolución de la PS2 y lo reduce a tu pantalla (supermuestreo): más alto es más "
     L"nítido y suave, y pide una tarjeta gráfica más rápida. Si el juego va a tirones, elige una más baja.",
     L"Desenha o jogo num múltiplo da resolução do PS2 e reduz para a sua tela (supersampling): mais alto é mais nítido e "
     L"suave, e exige uma placa de vídeo mais rápida. Se o jogo engasgar, escolha uma menor.",
     L"Affiche le jeu à un multiple de la résolution de la PS2 puis le réduit à votre écran (suréchantillonnage) : plus "
     L"haut est plus net et plus fluide, mais demande une carte graphique plus rapide. Si le jeu saccade, choisissez plus bas.",
     L"Berechnet das Spiel in einem Vielfachen der PS2-Auflösung und rechnet es auf deinen Bildschirm herunter "
     L"(Supersampling): höher ist schärfer und ruhiger, braucht aber eine schnellere Grafikkarte. Ruckelt das Spiel, wähl weniger.",
     L"Disegna il gioco a un multiplo della risoluzione PS2 e lo riduce al tuo schermo (supersampling): più alto è più "
     L"nitido e fluido, ma richiede una scheda video più veloce. Se il gioco scatta, scegli un valore più basso."},
    {L"60 doubles the PlayStation 2's 30 frames per second in races, with the game at its normal speed. 30 is the original.",
     L"60 duplica los 30 fotogramas por segundo de la PlayStation 2 en carrera, con el juego a su velocidad normal. 30 es el original.",
     L"60 dobra os 30 quadros por segundo do PlayStation 2 nas corridas, com o jogo na velocidade normal. 30 é o original.",
     L"60 double les 30 images par seconde de la PlayStation 2 en course, le jeu gardant sa vitesse normale. 30 est l'original.",
     L"60 verdoppelt die 30 Bilder pro Sekunde der PlayStation 2 im Rennen, bei normaler Spielgeschwindigkeit. 30 ist das Original.",
     L"60 raddoppia i 30 fotogrammi al secondo della PlayStation 2 in gara, con il gioco alla velocità normale. 30 è l'originale."},
    {L"16:9 shows a wider view in races and keeps the menus' shape. Changing between 16:9 and 4:3 takes effect the next "
     L"time the game starts.",
     L"16:9 muestra una vista más amplia en carrera y respeta la forma de los menús. El cambio entre 16:9 y 4:3 se aplica "
     L"la próxima vez que se inicie el juego.",
     L"16:9 mostra uma visão mais ampla nas corridas e mantém o formato dos menus. A troca entre 16:9 e 4:3 vale a partir "
     L"da próxima vez que o jogo abrir.",
     L"16:9 offre une vue plus large en course et garde la forme des menus. Le passage entre 16:9 et 4:3 s'applique au "
     L"prochain lancement du jeu.",
     L"16:9 zeigt im Rennen mehr von der Strecke und lässt die Menüs in Form. Ein Wechsel zwischen 16:9 und 4:3 gilt ab dem "
     L"nächsten Spielstart.",
     L"16:9 mostra una visuale più ampia in gara e mantiene la forma dei menu. Il passaggio tra 16:9 e 4:3 vale dal prossimo "
     L"avvio del gioco."},
    {L"Full screen covers the whole monitor. In the game, Alt+Enter or F11 switches at any time.",
     L"Pantalla completa ocupa todo el monitor. En el juego, Alt+Intro o F11 cambia en cualquier momento.",
     L"Tela cheia ocupa o monitor inteiro. No jogo, Alt+Enter ou F11 alterna a qualquer momento.",
     L"Le plein écran couvre tout le moniteur. En jeu, Alt+Entrée ou F11 bascule à tout moment.",
     L"Vollbild füllt den ganzen Monitor. Im Spiel schaltet Alt+Enter oder F11 jederzeit um.",
     L"Schermo intero occupa tutto il monitor. In gioco, Alt+Invio o F11 cambia in qualsiasi momento."},
    {L"On: steady motion without tearing. Off: slightly lower delay; the picture may tear.",
     L"Activado: movimiento estable sin cortes. Desactivado: algo menos de retraso; la imagen puede cortarse.",
     L"Ligado: movimento estável, sem cortes. Desligado: um pouco menos de atraso; a imagem pode rasgar.",
     L"Activé : mouvement stable sans déchirure. Désactivé : un peu moins de latence ; l'image peut se déchirer.",
     L"An: ruhige Bewegung ohne Tearing. Aus: etwas weniger Verzögerung; das Bild kann zerreißen.",
     L"Attivo: movimento stabile senza strappi. Disattivo: un po' meno ritardo; l'immagine può strapparsi."},
    {L"How the picture is scaled to your screen. Sharp bilinear keeps it crisp without jagged edges.",
     L"Cómo se escala la imagen a tu pantalla. Bilineal nítido la mantiene definida sin bordes dentados.",
     L"Como a imagem é ajustada à sua tela. Bilinear nítido mantém tudo definido sem serrilhado.",
     L"Comment l'image est mise à l'échelle de votre écran. Bilinéaire net la garde précise sans escaliers.",
     L"Wie das Bild auf deinen Bildschirm skaliert wird. Scharf bilinear hält es klar ohne Treppenkanten.",
     L"Come l'immagine viene adattata allo schermo. Bilineare nitido la mantiene definita senza scalettature."},
    {L"Adds contrast to edges. Off or Low suits most screens; higher values can make edges shimmer.",
     L"Añade contraste a los bordes. Desactivado o Bajo va bien en casi todas las pantallas; más alto puede hacer que los bordes parpadeen.",
     L"Adiciona contraste às bordas. Desligado ou Baixo serve para quase todas as telas; valores maiores podem fazer as bordas tremerem.",
     L"Ajoute du contraste aux contours. Désactivé ou Faible convient à la plupart des écrans ; plus haut peut faire scintiller les bords.",
     L"Verstärkt den Kontrast an Kanten. Aus oder Niedrig passt zu den meisten Bildschirmen; höhere Werte können Kanten flimmern lassen.",
     L"Aggiunge contrasto ai bordi. Disattivo o Basso va bene per quasi tutti gli schermi; valori più alti possono far tremolare i bordi."},
    {L"Keeps textures on the road and other surfaces at a slant sharp into the distance instead of smearing them (texture packs "
     L"only). Off is the old smoother look; higher costs a little speed.",
     L"Mantiene nítidas hacia la distancia las texturas de la carretera y de otras superficies vistas de lado, en vez de difuminarlas "
     L"(solo con paquetes de texturas). Desactivado es el aspecto suave de antes; más alto cuesta algo de velocidad.",
     L"Mantém nítidas até a distância as texturas da pista e de outras superfícies vistas de lado, em vez de borrá-las (somente com "
     L"pacotes de texturas). Desligado é o visual mais suave de antes; valores maiores custam um pouco de desempenho.",
     L"Garde nettes au loin les textures de la route et des autres surfaces vues de biais, au lieu de les étaler (packs de textures "
     L"uniquement). Désactivé donne l'ancien rendu plus doux ; une valeur plus haute coûte un peu de vitesse.",
     L"Hält Texturen von Straße und anderen schräg gesehenen Flächen bis in die Ferne scharf, statt sie zu verschmieren (nur mit "
     L"Texturpaketen). Aus ist die alte, weichere Optik; höhere Werte kosten etwas Geschwindigkeit.",
     L"Mantiene nitide fino in lontananza le texture della strada e delle altre superfici viste di sbieco, invece di sfocarle (solo con "
     L"pacchetti di texture). Disattivo è l'aspetto più morbido di prima; valori più alti costano un po' di velocità."},
    {L"Smooths jagged edges (FXAA). Works at every internal resolution; at the highest ones the picture is already "
     L"smooth, so the difference is small.",
     L"Suaviza los bordes dentados (FXAA). Funciona con cualquier resolución interna; en las más altas la imagen ya se ve "
     L"suave, así que la diferencia es pequeña.",
     L"Suaviza as bordas serrilhadas (FXAA). Funciona em qualquer resolução interna; nas mais altas a imagem já fica "
     L"suave, então a diferença é pequena.",
     L"Adoucit les bords en escalier (FXAA). Fonctionne à toutes les résolutions internes ; aux plus hautes, l'image est "
     L"déjà lisse et la différence est faible.",
     L"Glättet treppenartige Kanten (FXAA). Wirkt bei jeder internen Auflösung; bei den höchsten ist das Bild schon "
     L"glatt, der Unterschied ist also gering.",
     L"Ammorbidisce i bordi seghettati (FXAA). Funziona con ogni risoluzione interna; con le più alte l'immagine è già "
     L"liscia, quindi la differenza è minima."},
    {L"Darkens alternate lines like a CRT television.", L"Oscurece líneas alternas como un televisor de tubo.",
     L"Escurece linhas alternadas como uma TV de tubo.", L"Assombrit une ligne sur deux comme un téléviseur cathodique.",
     L"Dunkelt jede zweite Zeile ab wie ein Röhrenfernseher.", L"Scurisce le righe alterne come un televisore a tubo catodico."},
    {L"GPU draws the game with your graphics card (fast, with every picture option). Software is a slower reference kept "
     L"for comparison.",
     L"GPU dibuja el juego con tu tarjeta gráfica (rápido, con todas las opciones de imagen). Software es una referencia "
     L"más lenta que se conserva para comparar.",
     L"GPU desenha o jogo com a sua placa de vídeo (rápido, com todas as opções de imagem). Software é uma referência mais "
     L"lenta mantida para comparação.",
     L"GPU dessine le jeu avec votre carte graphique (rapide, avec toutes les options d'image). Logiciel est une référence "
     L"plus lente conservée pour comparer.",
     L"GPU zeichnet das Spiel mit deiner Grafikkarte (schnell, mit allen Bildoptionen). Software ist eine langsamere "
     L"Referenz zum Vergleichen.",
     L"GPU disegna il gioco con la tua scheda video (veloce, con tutte le opzioni d'immagine). Software è un riferimento "
     L"più lento tenuto per confronto."},
    {L"Filters", L"Filtros", L"Filtros", L"Filtres", L"Filter", L"Filtri"},
    {L"16:9 Layout", L"Disposición 16:9", L"Layout 16:9", L"Disposition 16:9", L"16:9-Layout", L"Layout 16:9"},
    {L"In 16:9, the menus and movies keep their 4:3 shape. Matched edges continues the picture's own edge colours into the side bars; Black leaves them plain.",
     L"En 16:9, los menús y las películas conservan su forma 4:3. Bordes extendidos continúa los colores del borde de la imagen en las barras laterales; Negras las deja lisas.",
     L"Em 16:9, os menus e os filmes mantêm o formato 4:3. Bordas estendidas continua as cores da borda da imagem nas barras laterais; Pretas as deixa lisas.",
     L"En 16:9, les menus et les films gardent leur forme 4:3. Bords prolongés prolonge les couleurs du bord de l'image dans les bandes latérales ; Noires les laisse unies.",
     L"In 16:9 behalten Menüs und Filme ihre 4:3-Form. Angepasste Ränder setzt die Randfarben des Bildes in den Seitenbalken fort; Schwarz lässt sie einfarbig.",
     L"In 16:9 i menu e i filmati mantengono la forma 4:3. Bordi estesi continua i colori del bordo dell'immagine nelle barre laterali; Nere le lascia piene."},
    {L"In 16:9 races, puts the speedometer and the other HUD elements at the screen's edges, where the 4:3 picture had them, instead of squeezed towards the middle.",
     L"En las carreras en 16:9, pone el velocímetro y el resto del HUD en los bordes de la pantalla, donde los tenía la imagen 4:3, en lugar de apretados hacia el centro.",
     L"Nas corridas em 16:9, coloca o velocímetro e o resto do HUD nas bordas da tela, onde a imagem 4:3 os tinha, em vez de apertados para o centro.",
     L"Dans les courses en 16:9, place le compteur et le reste de l'affichage aux bords de l'écran, là où l'image 4:3 les avait, au lieu de les serrer vers le centre.",
     L"In 16:9-Rennen sitzen Tacho und übrige Anzeigen an den Bildschirmrändern, wo das 4:3-Bild sie hatte, statt zur Mitte gequetscht.",
     L"Nelle gare in 16:9 mette il tachimetro e gli altri elementi dell'HUD ai bordi dello schermo, dove li aveva l'immagine 4:3, invece che stretti verso il centro."},
    {L"In 16:9, the game's own black bars (pre-race camera, countdown) run across the whole screen. Off keeps them as wide as the 4:3 picture.",
     L"En 16:9, las barras negras del propio juego (cámara previa a la carrera, cuenta atrás) cruzan toda la pantalla. Desactivado las deja tan anchas como la imagen 4:3.",
     L"Em 16:9, as barras pretas do próprio jogo (câmera pré-corrida, contagem regressiva) cruzam a tela toda. Desligado as mantém tão largas quanto a imagem 4:3.",
     L"En 16:9, les bandes noires du jeu (caméra d'avant-course, compte à rebours) traversent tout l'écran. Désactivé les garde aussi larges que l'image 4:3.",
     L"In 16:9 laufen die schwarzen Balken des Spiels (Kamerafahrt vor dem Rennen, Countdown) über den ganzen Bildschirm. Aus hält sie so breit wie das 4:3-Bild.",
     L"In 16:9 le barre nere del gioco (inquadratura pre-gara, conto alla rovescia) attraversano tutto lo schermo. Disattivo le mantiene larghe come l'immagine 4:3."},
    {L"Launcher Background", L"Fondo del launcher", L"Fundo do launcher", L"Arrière-plan du lanceur", L"Launcher-Hintergrund", L"Sfondo del launcher"},
    {L"Classic", L"Clásico", L"Clássico", L"Classique", L"Klassisch", L"Classico"},
    {L"Behind this window: a slow slideshow of your screenshots (the picture follows the mouse a little), or the plain blueprint grid.",
     L"Detrás de esta ventana: un pase lento de tus capturas (la imagen sigue un poco al ratón) o la simple cuadrícula azul.",
     L"Atrás desta janela: uma apresentação lenta das suas capturas (a imagem segue um pouco o mouse) ou a simples grade azul.",
     L"Derrière cette fenêtre : un lent diaporama de vos captures (l'image suit un peu la souris) ou la simple grille bleue.",
     L"Hinter diesem Fenster: eine langsame Diashow deiner Screenshots (das Bild folgt etwas der Maus) oder das schlichte blaue Raster.",
     L"Dietro questa finestra: una lenta presentazione dei tuoi screenshot (l'immagine segue un po' il mouse) oppure la semplice griglia blu."},
    {L"What happens when you quit the game: come back to this launcher, or close it too.",
     L"Qué pasa al salir del juego: volver a este launcher o cerrarlo también.",
     L"O que acontece ao sair do jogo: voltar a este launcher ou fechá-lo também.",
     L"Ce qui se passe quand vous quittez le jeu : revenir à ce lanceur, ou le fermer aussi.",
     L"Was nach dem Beenden des Spiels passiert: zurück zu diesem Launcher oder ihn auch schließen.",
     L"Cosa succede quando esci dal gioco: tornare a questo launcher o chiudere anche lui."},
    {L"The language of the launcher and of the in-game settings menu. The game's own text stays as it is on your disc.",
     L"El idioma del launcher y del menú de ajustes del juego. Los textos propios del juego quedan como están en tu disco.",
     L"O idioma do launcher e do menu de configurações do jogo. Os textos do próprio jogo ficam como estão no seu disco.",
     L"La langue du lanceur et du menu des paramètres en jeu. Les textes du jeu lui-même restent tels qu'ils sont sur votre disque.",
     L"Die Sprache des Launchers und des Einstellungsmenüs im Spiel. Die Texte des Spiels selbst bleiben so wie auf deiner Disc.",
     L"La lingua del launcher e del menu impostazioni in gioco. I testi del gioco restano come sono sul tuo disco."},
    // setting names and values (shared with the in-game menu)
    {L"Renderer", L"Renderizador", L"Renderizador", L"Rendu", L"Renderer", L"Renderer"},
    {L"Internal resolution", L"Resolución interna", L"Resolução interna", L"Résolution interne", L"Interne Auflösung", L"Risoluzione interna"},
    {L"Frame rate", L"Fotogramas por segundo", L"Taxa de quadros", L"Images par seconde", L"Bildrate", L"Frame rate"},
    {L"Display mode", L"Modo de pantalla", L"Modo de exibição", L"Mode d'affichage", L"Anzeigemodus", L"Modalità schermo"},
    {L"V-Sync", L"Sincronización vertical", L"V-Sync", L"Synchro verticale", L"V-Sync", L"V-Sync"},
    {L"Scaling filter", L"Filtro de escalado", L"Filtro de escala", L"Filtre de mise à l'échelle", L"Skalierungsfilter", L"Filtro di scala"},
    {L"Aspect ratio", L"Relación de aspecto", L"Proporção", L"Format d'image", L"Seitenverhältnis", L"Formato"},
    {L"Side bars", L"Barras laterales", L"Barras laterais", L"Bandes latérales", L"Seitenränder", L"Bande laterali"},
    {L"HUD at screen edges", L"HUD en los bordes de la pantalla", L"HUD nas bordas da tela", L"ATH aux bords de l'écran", L"HUD am Bildschirmrand", L"HUD ai bordi dello schermo"},
    {L"Letterbox to screen edges (16:9)", L"Barras negras hasta los bordes (16:9)", L"Barras pretas até às bordas (16:9)", L"Bandes noires jusqu'aux bords (16:9)", L"Letterbox bis zu den Bildschirmrändern (16:9)", L"Bande nere fino ai bordi (16:9)"},
    {L"Anti-aliasing", L"Antialiasing", L"Antisserrilhado", L"Anticrénelage", L"Kantenglättung", L"Antialiasing"},
    {L"Anisotropic filtering", L"Filtrado anisotrópico", L"Filtragem anisotrópica", L"Filtrage anisotrope", L"Anisotroper Filter", L"Filtro anisotropico"},
    {L"Sharpening", L"Nitidez", L"Nitidez", L"Netteté", L"Schärfe", L"Nitidezza"},
    {L"Scanlines", L"Líneas de barrido", L"Scanlines", L"Lignes de balayage", L"Scanlines", L"Scanline"},
    {L"Controller layout", L"Esquema del mando", L"Layout do controle", L"Disposition manette", L"Controller-Belegung", L"Configurazione controller"},
    {L"Language", L"Idioma", L"Idioma", L"Langue", L"Sprache", L"Lingua"},
    {L"Mouse in game menus", L"Ratón en los menús del juego", L"Mouse nos menus do jogo", L"Souris dans les menus du jeu", L"Maus in den Spielmenüs", L"Mouse nei menu del gioco"},
    {L"With the mouse, the game's own menus follow the pointer: hovering a line selects it, a left click accepts, a right click goes back, and the wheel changes the selected value. The keyboard and the controller still work and take over at once.",
     L"Con el ratón, los menús del propio juego siguen al puntero: pasar sobre una línea la selecciona, el clic izquierdo acepta, el derecho vuelve atrás y la rueda cambia el valor seleccionado. El teclado y el mando siguen funcionando y toman el control al instante.",
     L"Com o mouse, os menus do próprio jogo seguem o ponteiro: passar sobre uma linha a seleciona, o clique esquerdo aceita, o direito volta e a roda muda o valor selecionado. O teclado e o controle continuam funcionando e assumem na hora.",
     L"Avec la souris, les menus du jeu suivent le pointeur : survoler une ligne la sélectionne, le clic gauche valide, le clic droit revient en arrière et la molette change la valeur sélectionnée. Le clavier et la manette fonctionnent toujours et reprennent la main aussitôt.",
     L"Mit der Maus folgen die Menüs des Spiels dem Zeiger: Über eine Zeile fahren wählt sie aus, Linksklick bestätigt, Rechtsklick geht zurück und das Mausrad ändert den gewählten Wert. Tastatur und Controller funktionieren weiter und haben sofort Vorrang.",
     L"Con il mouse, i menu del gioco seguono il puntatore: passare su una riga la seleziona, il clic sinistro conferma, il destro torna indietro e la rotella cambia il valore selezionato. Tastiera e controller funzionano ancora e prendono subito il controllo."},
    {L"Software", L"Software", L"Software", L"Logiciel", L"Software", L"Software"},
    {L"1x (native)", L"1x (nativa)", L"1x (nativa)", L"1x (native)", L"1x (nativ)", L"1x (nativa)"},
    {L"30 (original)", L"30 (original)", L"30 (original)", L"30 (original)", L"30 (Original)", L"30 (originale)"},
    {L"Window", L"Ventana", L"Janela", L"Fenêtre", L"Fenster", L"Finestra"},
    {L"Off", L"Desactivado", L"Desligado", L"Désactivé", L"Aus", L"Disattivo"},
    {L"On", L"Activado", L"Ligado", L"Activé", L"An", L"Attivo"},
    {L"Sharp bilinear", L"Bilineal nítido", L"Bilinear nítido", L"Bilinéaire net", L"Scharf bilinear", L"Bilineare nitido"},
    {L"Bilinear", L"Bilineal", L"Bilinear", L"Bilinéaire", L"Bilinear", L"Bilineare"},
    {L"Nearest", L"Vecino más próximo", L"Vizinho mais próximo", L"Plus proche voisin", L"Nächster Nachbar", L"Vicino più prossimo"},
    {L"4:3 integer scale", L"4:3 escala entera", L"4:3 escala inteira", L"4:3 échelle entière", L"4:3 ganzzahlig", L"4:3 scala intera"},
    {L"Black", L"Negras", L"Pretas", L"Noires", L"Schwarz", L"Nere"},
    {L"Matched edges", L"Bordes extendidos", L"Bordas estendidas", L"Bords prolongés", L"Angepasste Ränder", L"Bordi estesi"},
    {L"Stretch", L"Estirar", L"Esticar", L"Étirer", L"Strecken", L"Allunga"},
    {L"Low", L"Bajo", L"Baixo", L"Faible", L"Niedrig", L"Basso"},
    {L"Medium", L"Medio", L"Médio", L"Moyen", L"Mittel", L"Medio"},
    {L"High", L"Alto", L"Alto", L"Élevé", L"Hoch", L"Alto"},
    {L"Light", L"Suave", L"Leve", L"Léger", L"Leicht", L"Leggero"},
    {L"Strong", L"Fuerte", L"Forte", L"Fort", L"Stark", L"Forte"},
    {L"Classic (PS2)", L"Clásico (PS2)", L"Clássico (PS2)", L"Classique (PS2)", L"Klassisch (PS2)", L"Classica (PS2)"},
    {L"Modern (triggers)", L"Moderno (gatillos)", L"Moderno (gatilhos)", L"Moderne (gâchettes)", L"Modern (Trigger)", L"Moderna (grilletti)"},
    {L"Custom", L"Personalizado", L"Personalizado", L"Personnalisé", L"Eigene", L"Personalizzata"},
    {L"Default", L"Predeterminado", L"Padrão", L"Par défaut", L"Standard", L"Predefinita"},
    {L"Original (1x)", L"Original (1x)", L"Original (1x)", L"Original (1x)", L"Original (1x)", L"Originale (1x)"},
    {L"Performance (2x)", L"Rendimiento (2x)", L"Desempenho (2x)", L"Performance (2x)", L"Leistung (2x)", L"Prestazioni (2x)"},
    {L"Balanced (3x)", L"Equilibrado (3x)", L"Equilibrado (3x)", L"Équilibré (3x)", L"Ausgewogen (3x)", L"Bilanciata (3x)"},
    {L"Quality (4x)", L"Calidad (4x)", L"Qualidade (4x)", L"Qualité (4x)", L"Qualität (4x)", L"Qualità (4x)"},
    {L"Ultra (6x)", L"Ultra (6x)", L"Ultra (6x)", L"Ultra (6x)", L"Ultra (6x)", L"Ultra (6x)"},
    {L"Maximum (8x)", L"Máximo (8x)", L"Máximo (8x)", L"Maximum (8x)", L"Maximum (8x)", L"Massima (8x)"},
    {L"Extreme (16x)", L"Extremo (16x)", L"Extremo (16x)", L"Extrême (16x)", L"Extrem (16x)", L"Estrema (16x)"},
    {L"Extreme (16x): needs 6 GB video memory", L"Extremo (16x): requiere 6 GB de memoria de vídeo", L"Extremo (16x): requer 6 GB de memória de vídeo", L"Extrême (16x) : nécessite 6 Go de mémoire vidéo", L"Extrem (16x): braucht 6 GB Grafikspeicher", L"Estrema (16x): richiede 6 GB di memoria video"},
    {L"Upscaler", L"Escalador", L"Ampliador", L"Upscaler", L"Hochskalierer", L"Upscaler"},
    {L"Real-ESRGAN Folder", L"Carpeta de Real-ESRGAN", L"Pasta do Real-ESRGAN", L"Dossier Real-ESRGAN", L"Real-ESRGAN-Ordner", L"Cartella Real-ESRGAN"},
    {L"(not set)", L"(sin definir)", L"(não definida)", L"(non défini)", L"(nicht gesetzt)", L"(non impostata)"},
    {L"HD Textures", L"Texturas HD", L"Texturas HD", L"Textures HD", L"HD-Texturen", L"Texture HD"},
    {L"Make HD Textures", L"Crear texturas HD", L"Criar texturas HD", L"Créer les textures HD", L"HD-Texturen erstellen", L"Crea texture HD"},
    {L"Open Textures Folder", L"Abrir carpeta de texturas", L"Abrir pasta de texturas", L"Ouvrir le dossier des textures", L"Texturordner öffnen", L"Apri cartella texture"},
    {L"Upscaler: the built-in Lanczos filter (smooth, nothing to install). For sharper results install Real-ESRGAN yourself and choose its folder above.", L"Escalador: el filtro Lanczos integrado (suave, sin instalar nada). Para un resultado más nítido, instala Real-ESRGAN tú mismo y elige su carpeta arriba.", L"Ampliador: o filtro Lanczos integrado (suave, nada a instalar). Para mais nitidez, instale o Real-ESRGAN você mesmo e escolha a pasta dele acima.", L"Upscaler : le filtre Lanczos intégré (lisse, rien à installer). Pour un résultat plus net, installez Real-ESRGAN vous-même et choisissez son dossier ci-dessus.", L"Hochskalierer: der eingebaute Lanczos-Filter (glatt, nichts zu installieren). Für schärfere Ergebnisse installiere Real-ESRGAN selbst und wähle oben seinen Ordner.", L"Upscaler: il filtro Lanczos integrato (morbido, nulla da installare). Per risultati più nitidi installa Real-ESRGAN da solo e scegli sopra la sua cartella."},
    {L"Upscaler: Real-ESRGAN for photographic textures (sharper; uses your graphics card), the built-in filter for flat menu and HUD art.", L"Escalador: Real-ESRGAN para texturas fotográficas (más nítido; usa tu tarjeta gráfica), el filtro integrado para el arte plano de menús y HUD.", L"Ampliador: Real-ESRGAN para texturas fotográficas (mais nítido; usa sua placa de vídeo), o filtro integrado para a arte plana de menus e HUD.", L"Upscaler : Real-ESRGAN pour les textures photographiques (plus net ; utilise votre carte graphique), le filtre intégré pour les visuels plats des menus et du HUD.", L"Hochskalierer: Real-ESRGAN für fotografische Texturen (schärfer; nutzt deine Grafikkarte), der eingebaute Filter für flache Menü- und HUD-Grafiken.", L"Upscaler: Real-ESRGAN per le texture fotografiche (più nitido; usa la scheda video), il filtro integrato per la grafica piatta di menu e HUD."},
    {L"hp2-texup.exe was not found next to the launcher. Install the game again (docs/GETTING-STARTED.md).", L"No se encontró hp2-texup.exe junto al launcher. Instala el juego de nuevo (docs/GETTING-STARTED.md).", L"hp2-texup.exe não foi encontrado ao lado do launcher. Instale o jogo novamente (docs/GETTING-STARTED.md).", L"hp2-texup.exe est introuvable à côté du launcher. Réinstallez le jeu (docs/GETTING-STARTED.md).", L"hp2-texup.exe wurde neben dem Launcher nicht gefunden. Installiere das Spiel erneut (docs/GETTING-STARTED.md).", L"hp2-texup.exe non è stato trovato accanto al launcher. Reinstalla il gioco (docs/GETTING-STARTED.md)."},
    {L"Real-ESRGAN is not included with the game: you install it yourself (see About for its licence). Nothing is downloaded or sent anywhere.", L"Real-ESRGAN no se incluye con el juego: lo instalas tú (consulta Acerca de para su licencia). No se descarga ni se envía nada.", L"O Real-ESRGAN não vem com o jogo: você mesmo o instala (veja Sobre para a licença). Nada é baixado nem enviado.", L"Real-ESRGAN n'est pas fourni avec le jeu : vous l'installez vous-même (voir À propos pour sa licence). Rien n'est téléchargé ni envoyé.", L"Real-ESRGAN gehört nicht zum Spiel: Du installierst es selbst (Lizenz siehe Info). Nichts wird heruntergeladen oder gesendet.", L"Real-ESRGAN non è incluso nel gioco: lo installi tu (vedi Informazioni per la licenza). Non viene scaricato né inviato nulla."},
    {L"Real-ESRGAN is not included with the game. To use it, download realesrgan-ncnn-vulkan-20220424-windows.zip (github.com/xinntao/Real-ESRGAN, Releases, v0.2.5.0), unzip it to any folder and choose that folder above. Licence: see About. The game and the launcher never download or send anything.", L"Real-ESRGAN no se incluye con el juego. Para usarlo, descarga realesrgan-ncnn-vulkan-20220424-windows.zip (github.com/xinntao/Real-ESRGAN, Releases, v0.2.5.0), descomprímelo en cualquier carpeta y elige esa carpeta arriba. Licencia: consulta Acerca de. El juego y el launcher nunca descargan ni envían nada.", L"O Real-ESRGAN não vem com o jogo. Para usá-lo, baixe realesrgan-ncnn-vulkan-20220424-windows.zip (github.com/xinntao/Real-ESRGAN, Releases, v0.2.5.0), descompacte-o em qualquer pasta e escolha essa pasta acima. Licença: veja Sobre. O jogo e o launcher nunca baixam nem enviam nada.", L"Real-ESRGAN n'est pas fourni avec le jeu. Pour l'utiliser, téléchargez realesrgan-ncnn-vulkan-20220424-windows.zip (github.com/xinntao/Real-ESRGAN, Releases, v0.2.5.0), décompressez-le dans le dossier de votre choix et choisissez ce dossier ci-dessus. Licence : voir À propos. Le jeu et le launcher ne téléchargent ni n'envoient jamais rien.", L"Real-ESRGAN gehört nicht zum Spiel. So nutzt du es: Lade realesrgan-ncnn-vulkan-20220424-windows.zip herunter (github.com/xinntao/Real-ESRGAN, Releases, v0.2.5.0), entpacke es in einen beliebigen Ordner und wähle diesen Ordner oben. Lizenz: siehe Info. Spiel und Launcher laden nie etwas herunter und senden nichts.", L"Real-ESRGAN non è incluso nel gioco. Per usarlo, scarica realesrgan-ncnn-vulkan-20220424-windows.zip (github.com/xinntao/Real-ESRGAN, Releases, v0.2.5.0), estrailo in una cartella qualsiasi e scegli quella cartella qui sopra. Licenza: vedi Informazioni. Il gioco e il launcher non scaricano né inviano mai nulla."},
    {L"Making HD textures: {0} of {1}", L"Creando texturas HD: {0} de {1}", L"Criando texturas HD: {0} de {1}", L"Création des textures HD : {0} sur {1}", L"HD-Texturen werden erstellt: {0} von {1}", L"Creazione texture HD: {0} di {1}"},
    {L"{0} made, {1} kept, {2} failed", L"{0} creadas, {1} conservadas, {2} fallidas", L"{0} criadas, {1} mantidas, {2} com falha", L"{0} créées, {1} conservées, {2} échouées", L"{0} erstellt, {1} behalten, {2} fehlgeschlagen", L"{0} create, {1} conservate, {2} non riuscite"},
    {L"Done: {0}", L"Listo: {0}", L"Pronto: {0}", L"Terminé : {0}", L"Fertig: {0}", L"Fatto: {0}"},
    // ---- prepared textures (ADR 0024) ----
    {L"Prepare Textures", L"Preparar texturas", L"Preparar texturas", L"Préparer les textures", L"Texturen vorbereiten", L"Prepara texture"},
    {L"prepared ({0})", L"preparadas ({0})", L"preparadas ({0})", L"préparées ({0})", L"vorbereitet ({0})", L"preparate ({0})"},
    {L"{0} of {1} prepared", L"{0} de {1} preparadas", L"{0} de {1} preparadas", L"{0} sur {1} préparées", L"{0} von {1} vorbereitet", L"{0} di {1} preparate"},
    {L"prepared textures need preparing again", L"hay que volver a preparar las texturas", L"é preciso preparar as texturas de novo",
     L"les textures doivent être préparées à nouveau", L"Texturen müssen neu vorbereitet werden", L"le texture vanno preparate di nuovo"},
    {L"not prepared", L"sin preparar", L"não preparadas", L"non préparées", L"nicht vorbereitet", L"non preparate"},
    {L"Prepare Textures again so the game loads the new ones without stutter.",
     L"Vuelve a pulsar «Preparar texturas» para que el juego cargue las nuevas sin tirones.",
     L"Use \"Preparar texturas\" de novo para o jogo carregar as novas sem travadas.",
     L"Relancez « Préparer les textures » pour que le jeu charge les nouvelles sans saccades.",
     L"Führe „Texturen vorbereiten“ erneut aus, damit das Spiel die neuen ohne Ruckler lädt.",
     L"Usa di nuovo «Prepara texture» perché il gioco carichi le nuove senza scatti."},
    {L"Prepare Textures decodes, checks and compresses the HD textures once (a minute or two), so the game loads them at once "
     L"instead of while you race. Run it again after making more.",
     L"«Preparar texturas» descodifica, comprueba y comprime las texturas HD una sola vez (uno o dos minutos), para que el juego "
     L"las cargue al instante en vez de durante la carrera. Vuelve a usarlo tras crear más.",
     L"\"Preparar texturas\" decodifica, verifica e comprime as texturas HD uma única vez (um ou dois minutos), para o jogo "
     L"carregá-las na hora em vez de durante a corrida. Use de novo depois de criar mais.",
     L"« Préparer les textures » décode, vérifie et compresse les textures HD une seule fois (une à deux minutes) : le jeu les "
     L"charge aussitôt au lieu de pendant la course. Relancez-le après en avoir créé d'autres.",
     L"„Texturen vorbereiten“ dekodiert, prüft und komprimiert die HD-Texturen einmalig (ein, zwei Minuten), damit das Spiel sie "
     L"sofort lädt statt während des Rennens. Nach dem Erstellen weiterer erneut ausführen.",
     L"«Prepara texture» decodifica, controlla e comprime le texture HD una volta sola (un minuto o due), così il gioco le "
     L"carica subito invece che durante la gara. Usalo di nuovo dopo averne create altre."},
    {L"Preparing textures: {0} of {1}", L"Preparando texturas: {0} de {1}", L"Preparando texturas: {0} de {1}", L"Préparation des textures : {0} sur {1}",
     L"Texturen werden vorbereitet: {0} von {1}", L"Preparazione texture: {0} di {1}"},
    {L"{0} textures prepared ({1}) in {2} s", L"{0} texturas preparadas ({1}) en {2} s", L"{0} texturas preparadas ({1}) em {2} s",
     L"{0} textures préparées ({1}) en {2} s", L"{0} Texturen vorbereitet ({1}) in {2} s", L"{0} texture preparate ({1}) in {2} s"},
    {L"Preparing the textures failed: {0} (details in prebuild.log)", L"No se pudieron preparar las texturas: {0} (detalles en prebuild.log)",
     L"Falha ao preparar as texturas: {0} (detalhes em prebuild.log)", L"La préparation des textures a échoué : {0} (détails dans prebuild.log)",
     L"Vorbereiten der Texturen fehlgeschlagen: {0} (Details in prebuild.log)", L"Preparazione delle texture non riuscita: {0} (dettagli in prebuild.log)"},
    {L"Some textures could not be prepared: {0} (details in prebuild.log)", L"Algunas texturas no se pudieron preparar: {0} (detalles en prebuild.log)",
     L"Algumas texturas não puderam ser preparadas: {0} (detalhes em prebuild.log)", L"Certaines textures n'ont pas pu être préparées : {0} (détails dans prebuild.log)",
     L"Einige Texturen konnten nicht vorbereitet werden: {0} (Details in prebuild.log)", L"Alcune texture non sono state preparate: {0} (dettagli in prebuild.log)"},
    {L"Cancelled. Nothing was changed: the game uses the textures as before.", L"Cancelado. No se cambió nada: el juego usa las texturas como antes.",
     L"Cancelado. Nada foi alterado: o jogo usa as texturas como antes.", L"Annulé. Rien n'a changé : le jeu utilise les textures comme avant.",
     L"Abgebrochen. Nichts wurde geändert: Das Spiel nutzt die Texturen wie bisher.", L"Annullato. Non è cambiato nulla: il gioco usa le texture come prima."},
    {L"Starting", L"Iniciando", L"Iniciando", L"Démarrage", L"Wird gestartet", L"Avvio"},
    {L"Cancelled. The textures already made are kept; run it again to continue.", L"Cancelado. Las texturas ya creadas se conservan; vuelve a ejecutarlo para continuar.", L"Cancelado. As texturas já criadas são mantidas; execute de novo para continuar.", L"Annulé. Les textures déjà créées sont conservées ; relancez pour continuer.", L"Abgebrochen. Bereits erstellte Texturen bleiben erhalten; starte erneut, um fortzufahren.", L"Annullato. Le texture già create vengono conservate; riavvia per continuare."},
    {L"Making the textures failed: {0} (details in texup.log)", L"No se pudieron crear las texturas: {0} (detalles en texup.log)", L"Falha ao criar as texturas: {0} (detalhes em texup.log)", L"La création des textures a échoué : {0} (détails dans texup.log)", L"Texturen konnten nicht erstellt werden: {0} (Details in texup.log)", L"Creazione delle texture non riuscita: {0} (dettagli in texup.log)"},
    {L"Some textures failed: {0} (details in texup.log)", L"Algunas texturas fallaron: {0} (detalles en texup.log)", L"Algumas texturas falharam: {0} (detalhes em texup.log)", L"Certaines textures ont échoué : {0} (détails dans texup.log)", L"Einige Texturen sind fehlgeschlagen: {0} (Details in texup.log)", L"Alcune texture non sono riuscite: {0} (dettagli in texup.log)"},
    {L"realesrgan-ncnn-vulkan.exe (with its models folder) was not found there: the built-in filter is used", L"No se encontró realesrgan-ncnn-vulkan.exe (con su carpeta models) allí: se usa el filtro integrado", L"realesrgan-ncnn-vulkan.exe (com a pasta models) não foi encontrado lá: o filtro integrado será usado", L"realesrgan-ncnn-vulkan.exe (avec son dossier models) est introuvable ici : le filtre intégré est utilisé", L"realesrgan-ncnn-vulkan.exe (mit seinem models-Ordner) wurde dort nicht gefunden: der eingebaute Filter wird verwendet", L"realesrgan-ncnn-vulkan.exe (con la sua cartella models) non è stato trovato lì: si usa il filtro integrato"},
    {L"Real-ESRGAN found: it will be used", L"Real-ESRGAN encontrado: se usará", L"Real-ESRGAN encontrado: será usado", L"Real-ESRGAN trouvé : il sera utilisé", L"Real-ESRGAN gefunden: Es wird verwendet", L"Real-ESRGAN trovato: verrà usato"},
    // ---- in-game settings menu ----
    {L"(restart)", L"(reiniciar)", L"(reiniciar)", L"(redémarrer)", L"(Neustart)", L"(riavvio)"},
    {L"Apply changes", L"Aplicar cambios", L"Aplicar alterações", L"Appliquer les changements", L"Änderungen anwenden", L"Applica modifiche"},
    {L"Back to game", L"Volver al juego", L"Voltar ao jogo", L"Retour au jeu", L"Zurück zum Spiel", L"Torna al gioco"},
    {L"Back to Display menu", L"Volver al menú Pantalla", L"Voltar ao menu Vídeo", L"Retour au menu Affichage", L"Zurück zum Anzeigemenü",
     L"Torna al menu Schermo"},
    {L"Apply the changes?", L"¿Aplicar los cambios?", L"Aplicar as alterações?", L"Appliquer les changements ?", L"Änderungen anwenden?",
     L"Applicare le modifiche?"},
    {L"Apply", L"Aplicar", L"Aplicar", L"Appliquer", L"Anwenden", L"Applica"},
    {L"Discard", L"Descartar", L"Descartar", L"Ignorer", L"Verwerfen", L"Scarta"},
    {L"Quit to Windows", L"Salir a Windows", L"Sair para o Windows", L"Quitter vers Windows", L"Zu Windows beenden", L"Esci a Windows"},
    {L"Quit to Windows?", L"¿Salir a Windows?", L"Sair para o Windows?", L"Quitter vers Windows ?", L"Zu Windows beenden?", L"Uscire a Windows?"},
    {L"The game closes. Progress since your last save is lost.", L"El juego se cierra. Se pierde el progreso desde tu último guardado.",
     L"O jogo é fechado. O progresso desde o último salvamento é perdido.", L"Le jeu se ferme. La progression depuis votre dernière sauvegarde est perdue.",
     L"Das Spiel wird beendet. Fortschritt seit dem letzten Speichern geht verloren.", L"Il gioco si chiude. I progressi dall'ultimo salvataggio vanno persi."},
    {L"Keep playing", L"Seguir jugando", L"Continuar jogando", L"Continuer à jouer", L"Weiterspielen", L"Continua a giocare"},
    {L"Quit", L"Salir", L"Sair", L"Quitter", L"Beenden", L"Esci"},
    {L"Select", L"Elegir", L"Selecionar", L"Choisir", L"Wählen", L"Scegli"},
    {L"Accept", L"Aceptar", L"Aceitar", L"Valider", L"Bestätigen", L"Conferma"},
    {L"Back", L"Atrás", L"Voltar", L"Retour", L"Zurück", L"Indietro"},
    // ---- Controls page ----
    {L"Controller", L"Mando", L"Controle", L"Manette", L"Controller", L"Controller"},
    {L"Keyboard", L"Teclado", L"Teclado", L"Clavier", L"Tastatur", L"Tastiera"},
    {L"Action (the game's Configuration A)", L"Acción (configuración A del juego)", L"Ação (configuração A do jogo)",
     L"Action (configuration A du jeu)", L"Aktion (Konfiguration A des Spiels)", L"Azione (configurazione A del gioco)"},
    {L"Key", L"Tecla", L"Tecla", L"Touche", L"Taste", L"Tasto"},
    {L"Key 2", L"Tecla 2", L"Tecla 2", L"Touche 2", L"Taste 2", L"Tasto 2"},
    {L"Controller 2", L"Mando 2", L"Controle 2", L"Manette 2", L"Controller 2", L"Controller 2"},
    {L"press a button", L"pulsa un botón", L"aperte um botão", L"appuyez sur un bouton", L"Knopf drücken", L"premi un pulsante"},
    {L"press a key", L"pulsa una tecla", L"aperte uma tecla", L"appuyez sur une touche", L"Taste drücken", L"premi un tasto"},
    {L"Restore Default Keyboard", L"Restaurar teclado original", L"Restaurar teclado padrão", L"Rétablir le clavier par défaut",
     L"Standard-Tastatur wiederherstellen", L"Ripristina tastiera predefinita"},
    {L"Restore Default Controller", L"Restaurar mando original", L"Restaurar controle padrão", L"Rétablir la manette par défaut",
     L"Standard-Controller wiederherstellen", L"Ripristina controller predefinito"},
    {L"Accelerate", L"Acelerar", L"Acelerar", L"Accélérer", L"Gas geben", L"Accelera"},
    {L"Brake / Reverse", L"Frenar / Marcha atrás", L"Frear / Ré", L"Freiner / Marche arrière", L"Bremsen / Rückwärts", L"Frena / Retromarcia"},
    {L"Steer left", L"Girar a la izquierda", L"Virar à esquerda", L"Tourner à gauche", L"Nach links lenken", L"Sterza a sinistra"},
    {L"Steer right", L"Girar a la derecha", L"Virar à direita", L"Tourner à droite", L"Nach rechts lenken", L"Sterza a destra"},
    {L"Handbrake", L"Freno de mano", L"Freio de mão", L"Frein à main", L"Handbremse", L"Freno a mano"},
    {L"Horn / Siren", L"Claxon / Sirena", L"Buzina / Sirene", L"Klaxon / Sirène", L"Hupe / Sirene", L"Clacson / Sirena"},
    {L"Change view", L"Cambiar vista", L"Mudar câmera", L"Changer de vue", L"Ansicht wechseln", L"Cambia visuale"},
    {L"Look back", L"Mirar atrás", L"Olhar para trás", L"Regarder derrière", L"Zurückschauen", L"Guarda indietro"},
    {L"Speed boost", L"Impulso de velocidad", L"Turbo", L"Boost de vitesse", L"Speed-Boost", L"Boost di velocità"},
    {L"Shift up / Zone Zoom", L"Subir marcha / Zone Zoom", L"Subir marcha / Zone Zoom", L"Rapport sup. / Zone Zoom",
     L"Hochschalten / Zone Zoom", L"Marcia su / Zone Zoom"},
    {L"Shift down / Zone Freeze", L"Bajar marcha / Zone Freeze", L"Reduzir marcha / Zone Freeze", L"Rapport inf. / Zone Freeze",
     L"Runterschalten / Zone Freeze", L"Marcia giù / Zone Freeze"},
    {L"Pause", L"Pausa", L"Pausa", L"Pause", L"Pause", L"Pausa"},
    {L"Cycle HUD", L"Cambiar HUD", L"Alternar HUD", L"Changer de HUD", L"HUD wechseln", L"Cambia HUD"},
    {L"Menu up", L"Menú arriba", L"Menu acima", L"Menu haut", L"Menü hoch", L"Menu su"},
    {L"Menu down", L"Menú abajo", L"Menu abaixo", L"Menu bas", L"Menü runter", L"Menu giù"},
    // ---- Memory card page ----
    {L"On the Card", L"En la tarjeta", L"No cartão", L"Sur la carte", L"Auf der Karte", L"Sulla scheda"},
    {L"Nothing yet. Saves show up here once the game has saved (career progress, settings).",
     L"Nada todavía. Las partidas aparecen aquí cuando el juego guarda (progreso, ajustes).",
     L"Nada ainda. Os saves aparecem aqui quando o jogo salvar (progresso, configurações).",
     L"Rien pour l'instant. Les sauvegardes apparaissent ici dès que le jeu a sauvegardé (progression, paramètres).",
     L"Noch nichts. Spielstände erscheinen hier, sobald das Spiel gespeichert hat (Karriere, Einstellungen).",
     L"Ancora niente. I salvataggi compaiono qui quando il gioco salva (carriera, impostazioni)."},
    {L"Back Up Now", L"Copiar ahora", L"Fazer backup", L"Sauvegarder", L"Jetzt sichern", L"Backup ora"},
    {L"Open Folder", L"Abrir carpeta", L"Abrir pasta", L"Ouvrir le dossier", L"Ordner öffnen", L"Apri cartella"},
    {L"Backups", L"Copias de seguridad", L"Backups", L"Sauvegardes", L"Sicherungen", L"Backup"},
    {L"No backups yet. A backup is a copy of the whole card, and restoring one keeps the current card as a backup too - so "
     L"nothing gets lost.",
     L"Aún no hay copias. Una copia es la tarjeta entera, y al restaurar una la tarjeta actual también se guarda como copia: "
     L"no se pierde nada.",
     L"Nenhum backup ainda. Um backup é uma cópia do cartão inteiro, e restaurar um guarda o cartão atual como backup também "
     L"– nada se perde.",
     L"Aucune sauvegarde pour l'instant. Une sauvegarde copie toute la carte, et en restaurer une conserve aussi la carte "
     L"actuelle – rien ne se perd.",
     L"Noch keine Sicherungen. Eine Sicherung kopiert die ganze Karte, und beim Wiederherstellen wird die aktuelle Karte "
     L"ebenfalls gesichert – nichts geht verloren.",
     L"Nessun backup ancora. Un backup copia l'intera scheda, e ripristinarne uno salva anche la scheda attuale – non si "
     L"perde nulla."},
    {L"Press again to restore", L"Pulsa otra vez para restaurar", L"Aperte de novo para restaurar", L"Appuyez encore pour restaurer",
     L"Nochmal drücken zum Wiederherstellen", L"Premi di nuovo per ripristinare"},
    {L"Restore", L"Restaurar", L"Restaurar", L"Restaurer", L"Wiederherstellen", L"Ripristina"},
    {L"Backup saved: {0}", L"Copia guardada: {0}", L"Backup salvo: {0}", L"Sauvegarde enregistrée : {0}", L"Sicherung gespeichert: {0}",
     L"Backup salvato: {0}"},
    {L"The memory card is empty: nothing to back up.", L"La tarjeta está vacía: no hay nada que copiar.",
     L"O cartão está vazio: nada para salvar.", L"La carte est vide : rien à sauvegarder.", L"Die Karte ist leer: nichts zu sichern.",
     L"La scheda è vuota: niente da salvare."},
    {L"Restored the backup of {0}", L"Restaurada la copia del {0}", L"Backup de {0} restaurado", L"Sauvegarde du {0} restaurée",
     L"Sicherung vom {0} wiederhergestellt", L"Ripristinato il backup del {0}"},
    {L"That backup is empty.", L"Esa copia está vacía.", L"Esse backup está vazio.", L"Cette sauvegarde est vide.", L"Diese Sicherung ist leer.",
     L"Quel backup è vuoto."},
    // ---- Screenshots page ----
    {L"No screenshots yet", L"Aún no hay capturas", L"Nenhuma captura ainda", L"Pas encore de captures", L"Noch keine Screenshots",
     L"Ancora nessuno screenshot"},
    {L"Press F12 while you play. Your newest one also shows up on the Play page.",
     L"Pulsa F12 mientras juegas. La más reciente también aparece en la página Jugar.",
     L"Aperte F12 enquanto joga. A mais recente também aparece na página Jogar.",
     L"Appuyez sur F12 pendant que vous jouez. La plus récente s'affiche aussi sur la page Jouer.",
     L"Drück beim Spielen F12. Der neueste erscheint auch auf der Seite Spielen.",
     L"Premi F12 mentre giochi. Il più recente compare anche nella pagina Gioca."},
    {L"Taken with F12 in the game.", L"Hechas con F12 en el juego.", L"Feitas com F12 no jogo.", L"Prises avec F12 en jeu.",
     L"Mit F12 im Spiel aufgenommen.", L"Scattati con F12 in gioco."},
    {L"Row {0}-{1} of {2}", L"Fila {0}-{1} de {2}", L"Linha {0}-{1} de {2}", L"Rangée {0}-{1} sur {2}", L"Reihe {0}-{1} von {2}",
     L"Riga {0}-{1} di {2}"},
    {L"{0}   ·   {1} of {2}   ·   ← → browse   ·   Esc close", L"{0}   ·   {1} de {2}   ·   ← → navegar   ·   Esc cerrar",
     L"{0}   ·   {1} de {2}   ·   ← → navegar   ·   Esc fechar", L"{0}   ·   {1} sur {2}   ·   ← → parcourir   ·   Échap fermer",
     L"{0}   ·   {1} von {2}   ·   ← → blättern   ·   Esc schließen", L"{0}   ·   {1} di {2}   ·   ← → sfoglia   ·   Esc chiudi"},
    // ---- progress ----
    {L"{0} of {1}  ·  {2} MB/s", L"{0} de {1}  ·  {2} MB/s", L"{0} de {1}  ·  {2} MB/s", L"{0} sur {1}  ·  {2} Mo/s",
     L"{0} von {1}  ·  {2} MB/s", L"{0} di {1}  ·  {2} MB/s"},
    {L"about {0} left", L"quedan unos {0}", L"faltam cerca de {0}", L"environ {0} restantes", L"noch etwa {0}", L"circa {0} rimasti"},
    {L"Copying {0}", L"Copiando {0}", L"Copiando {0}", L"Copie de {0}", L"Kopiere {0}", L"Copia di {0}"},
    {L"Checking {0}", L"Comprobando {0}", L"Verificando {0}", L"Vérification de {0}", L"Prüfe {0}", L"Controllo di {0}"},
    {L"Reading the game's program", L"Leyendo el programa del juego", L"Lendo o programa do jogo", L"Lecture du programme du jeu",
     L"Lese das Spielprogramm", L"Lettura del programma del gioco"},
    {L"Translating the game's program", L"Traduciendo el programa del juego", L"Traduzindo o programa do jogo",
     L"Traduction du programme du jeu", L"Übersetze das Spielprogramm", L"Traduzione del programma del gioco"},
    {L"Compiling the game's code for your processor", L"Compilando el código del juego para tu procesador",
     L"Compilando o código do jogo para o seu processador", L"Compilation du code du jeu pour votre processeur",
     L"Kompiliere den Spielcode für deinen Prozessor", L"Compilazione del codice del gioco per il tuo processore"},
    {L"Linking", L"Enlazando", L"Vinculando", L"Édition des liens", L"Verlinke", L"Collegamento"},
    // ---- times ----
    {L"just now", L"hace un momento", L"agora mesmo", L"à l'instant", L"gerade eben", L"poco fa"},
    {L"{0} min ago", L"hace {0} min", L"há {0} min", L"il y a {0} min", L"vor {0} Min.", L"{0} min fa"},
    {L"{0} h ago", L"hace {0} h", L"há {0} h", L"il y a {0} h", L"vor {0} Std.", L"{0} h fa"},
    {L"yesterday", L"ayer", L"ontem", L"hier", L"gestern", L"ieri"},
    {L"{0} days ago", L"hace {0} días", L"há {0} dias", L"il y a {0} jours", L"vor {0} Tagen", L"{0} giorni fa"},
    {L"a month ago", L"hace un mes", L"há um mês", L"il y a un mois", L"vor einem Monat", L"un mese fa"},
    {L"{0} months ago", L"hace {0} meses", L"há {0} meses", L"il y a {0} mois", L"vor {0} Monaten", L"{0} mesi fa"},
    {L"less than a minute", L"menos de un minuto", L"menos de um minuto", L"moins d'une minute", L"weniger als eine Minute",
     L"meno di un minuto"},
    {L"{0} h {1} min", L"{0} h {1} min", L"{0} h {1} min", L"{0} h {1} min", L"{0} Std. {1} Min.", L"{0} h {1} min"},
    {L"{0} min", L"{0} min", L"{0} min", L"{0} min", L"{0} Min.", L"{0} min"},
    // ---- Disc & setup page ----
    {L"Disc Folder", L"Carpeta del disco", L"Pasta do disco", L"Dossier du disque", L"Disc-Ordner", L"Cartella del disco"},
    {L"Edition", L"Edición", L"Edição", L"Édition", L"Ausgabe", L"Edizione"},
    {L"Disc Files", L"Archivos del disco", L"Arquivos do disco", L"Fichiers du disque", L"Disc-Dateien", L"File del disco"},
    {L"Game", L"Juego", L"Jogo", L"Jeu", L"Spiel", L"Gioco"},
    {L"Recompiler", L"Recompilador", L"Recompilador", L"Recompilateur", L"Recompiler", L"Ricompilatore"},
    {L"(none)", L"(ninguna)", L"(nenhuma)", L"(aucun)", L"(keiner)", L"(nessuna)"},
    {L"North America, SLUS-20362 (supported)", L"Norteamérica, SLUS-20362 (compatible)", L"América do Norte, SLUS-20362 (compatível)",
     L"Amérique du Nord, SLUS-20362 (pris en charge)", L"Nordamerika, SLUS-20362 (unterstützt)", L"Nord America, SLUS-20362 (supportata)"},
    {L"All files match the original disc (checked {0})", L"Todos los archivos coinciden con el original (comprobado {0})",
     L"Todos os arquivos batem com o original (verificado {0})", L"Tous les fichiers correspondent à l'original (vérifié {0})",
     L"Alle Dateien stimmen mit dem Original überein (geprüft {0})", L"Tutti i file corrispondono all'originale (verificato {0})"},
    {L"Not checked file by file yet", L"Aún no comprobado archivo por archivo", L"Ainda não verificado arquivo por arquivo",
     L"Pas encore vérifié fichier par fichier", L"Noch nicht Datei für Datei geprüft", L"Non ancora verificato file per file"},
    {L"Prepared for this version", L"Preparado para esta versión", L"Preparado para esta versão", L"Préparé pour cette version",
     L"Für diese Version vorbereitet", L"Preparato per questa versione"},
    {L"Checking...", L"Comprobando...", L"Verificando...", L"Vérification...", L"Prüfe...", L"Controllo..."},
    {L"Made by another version: prepare again", L"Hecho por otra versión: preparar de nuevo", L"Feito por outra versão: preparar de novo",
     L"Fait par une autre version : préparer à nouveau", L"Von einer anderen Version: neu vorbereiten", L"Fatto da un'altra versione: prepara di nuovo"},
    {L"hp2recomp.exe not found", L"No se encuentra hp2recomp.exe", L"hp2recomp.exe não encontrado", L"hp2recomp.exe introuvable",
     L"hp2recomp.exe nicht gefunden", L"hp2recomp.exe non trovato"},
    {L"Cancel", L"Cancelar", L"Cancelar", L"Annuler", L"Abbrechen", L"Annulla"},
    {L"Check All Files", L"Comprobar archivos", L"Verificar arquivos", L"Vérifier les fichiers", L"Alle Dateien prüfen", L"Verifica i file"},
    {L"Prepare Again", L"Preparar de nuevo", L"Preparar de novo", L"Préparer à nouveau", L"Neu vorbereiten", L"Prepara di nuovo"},
    {L"Change Disc...", L"Cambiar disco...", L"Trocar disco...", L"Changer de disque...", L"Disc wechseln...", L"Cambia disco..."},
    {L"Open Game Folder", L"Abrir carpeta del juego", L"Abrir pasta do jogo", L"Ouvrir le dossier du jeu", L"Spielordner öffnen",
     L"Apri cartella del gioco"},
    {L"Desktop Shortcut", L"Acceso directo", L"Atalho na área de trabalho", L"Raccourci sur le bureau", L"Desktop-Verknüpfung",
     L"Collegamento sul desktop"},
    {L"Your disc is only ever read. Nothing is downloaded and nothing leaves this PC.",
     L"Tu disco solo se lee. No se descarga nada y nada sale de este PC.", L"Seu disco só é lido. Nada é baixado e nada sai deste PC.",
     L"Votre disque est seulement lu. Rien n'est téléchargé et rien ne quitte ce PC.",
     L"Deine Disc wird nur gelesen. Nichts wird heruntergeladen, nichts verlässt diesen PC.",
     L"Il tuo disco viene solo letto. Non si scarica nulla e nulla lascia questo PC."},
    // ---- About page ----
    {L"What this is", L"Qué es esto", L"O que é isto", L"De quoi s'agit-il", L"Was das ist", L"Cos'è"},
    {L"Made with AI", L"Hecho con IA", L"Feito com IA", L"Fait avec l'IA", L"Mit KI gemacht", L"Fatto con l'IA"},
    {L"Credits", L"Créditos", L"Créditos", L"Crédits", L"Credits", L"Crediti"},
    {L"Legal", L"Aviso legal", L"Aviso legal", L"Mentions légales", L"Rechtliches", L"Note legali"},
    {L"HotPursuit2PC runs Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) natively on Windows. The game's program on "
     L"your own disc is translated into PC code right on your computer: no emulator, and no game files come with it.",
     L"HotPursuit2PC ejecuta Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) de forma nativa en Windows. El programa del "
     L"juego de tu propio disco se traduce a código de PC en tu ordenador: sin emulador y sin archivos del juego incluidos.",
     L"HotPursuit2PC roda Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) nativamente no Windows. O programa do jogo do "
     L"seu próprio disco é traduzido para código de PC no seu computador: sem emulador e sem arquivos do jogo inclusos.",
     L"HotPursuit2PC fait tourner Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) nativement sous Windows. Le programme du "
     L"jeu de votre propre disque est traduit en code PC sur votre ordinateur : pas d'émulateur, et aucun fichier du jeu fourni.",
     L"HotPursuit2PC lässt Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) nativ unter Windows laufen. Das Spielprogramm "
     L"deiner eigenen Disc wird direkt auf deinem PC in PC-Code übersetzt: kein Emulator, und keine Spieldateien dabei.",
     L"HotPursuit2PC fa girare Need for Speed: Hot Pursuit 2 (PlayStation 2, 2002) nativamente su Windows. Il programma del "
     L"gioco dal tuo disco viene tradotto in codice PC sul tuo computer: niente emulatore e nessun file del gioco incluso."},
    {L"I started this project to get hands-on with building software together with AI. Almost all of the code was written "
     L"by an AI coding agent (Claude, in Claude Code) under my direction. AI isn't going away - it's a tool, and a pretty "
     L"good one for bringing the games of my childhood to the PC. More in the project's README.",
     L"Empecé este proyecto para aprender a crear software junto a una IA. Casi todo el código lo escribió un agente de "
     L"programación con IA (Claude, en Claude Code) bajo mi dirección. La IA no se va a ir: es una herramienta, y bastante "
     L"buena para traer los juegos de mi infancia al PC. Más en el README del proyecto.",
     L"Comecei este projeto para aprender a criar software junto com uma IA. Quase todo o código foi escrito por um agente de "
     L"programação com IA (Claude, no Claude Code) sob minha direção. A IA não vai embora: é uma ferramenta, e das boas para "
     L"trazer os jogos da minha infância para o PC. Mais no README do projeto.",
     L"J'ai lancé ce projet pour apprendre à créer des logiciels avec une IA. Presque tout le code a été écrit par un agent "
     L"de programmation IA (Claude, dans Claude Code) sous ma direction. L'IA ne va pas disparaître : c'est un outil, et un "
     L"plutôt bon pour amener les jeux de mon enfance sur PC. Plus dans le README du projet.",
     L"Ich habe dieses Projekt gestartet, um Software zusammen mit KI zu bauen. Fast der ganze Code stammt von einem "
     L"KI-Programmieragenten (Claude, in Claude Code) unter meiner Leitung. KI verschwindet nicht – sie ist ein Werkzeug, und "
     L"ein ziemlich gutes, um die Spiele meiner Kindheit auf den PC zu bringen. Mehr im README des Projekts.",
     L"Ho iniziato questo progetto per imparare a creare software insieme a un'IA. Quasi tutto il codice è stato scritto da "
     L"un agente di programmazione IA (Claude, in Claude Code) sotto la mia direzione. L'IA non se ne andrà: è uno strumento, "
     L"e anche ottimo per portare i giochi della mia infanzia su PC. Altro nel README del progetto."},
    {L"Widescreen and 60 fps values from the PCSX2 community patches by nemesis2000, Aero_ and asasega - thank you! Code "
     L"generation by LLVM (Apache 2.0 with LLVM exceptions). The Play! emulator (BSD 2-Clause) was a reference during "
     L"development; none of it is in the native game.\n"
     L"Optional, not included: HD Textures can use Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) and ncnn (BSD 3-Clause, Tencent) if you install them yourself. Licences: THIRD_PARTY_NOTICES.md.",
     L"Valores de pantalla panorámica y 60 fps de los parches de la comunidad de PCSX2 de nemesis2000, Aero_ y asasega: ¡gracias! "
     L"Generación de código con LLVM (Apache 2.0 con excepciones LLVM). El emulador Play! (BSD 2-Clause) sirvió de referencia "
     L"durante el desarrollo; nada de él está en el juego nativo.\n"
     L"Opcional, no incluido: Texturas HD puede usar Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) y ncnn (BSD 3-Clause, Tencent) si los instalas tú. Licencias: THIRD_PARTY_NOTICES.md.",
     L"Valores de widescreen e 60 fps dos patches da comunidade PCSX2 de nemesis2000, Aero_ e asasega – obrigado! Geração de "
     L"código pelo LLVM (Apache 2.0 com exceções LLVM). O emulador Play! (BSD 2-Clause) foi referência durante o "
     L"desenvolvimento; nada dele está no jogo nativo.\n"
     L"Opcional, não incluído: Texturas HD pode usar Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) e ncnn (BSD 3-Clause, Tencent) se você os instalar. Licenças: THIRD_PARTY_NOTICES.md.",
     L"Valeurs écran large et 60 fps issues des patchs de la communauté PCSX2 de nemesis2000, Aero_ et asasega – merci ! "
     L"Génération de code par LLVM (Apache 2.0 avec exceptions LLVM). L'émulateur Play! (BSD 2-Clause) a servi de référence "
     L"pendant le développement ; rien de lui n'est dans le jeu natif.\n"
     L"Facultatif, non inclus : Textures HD peut utiliser Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) et ncnn (BSD 3-Clause, Tencent) si vous les installez vous-même. Licences : THIRD_PARTY_NOTICES.md.",
     L"Breitbild- und 60-fps-Werte aus den PCSX2-Community-Patches von nemesis2000, Aero_ und asasega – danke! Codeerzeugung "
     L"mit LLVM (Apache 2.0 mit LLVM-Ausnahmen). Der Emulator Play! (BSD 2-Clause) war während der Entwicklung eine Referenz; "
     L"nichts davon steckt im nativen Spiel.\n"
     L"Optional, nicht enthalten: HD-Texturen kann Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) und ncnn (BSD 3-Clause, Tencent) nutzen, wenn du sie selbst installierst. Lizenzen: THIRD_PARTY_NOTICES.md.",
     L"Valori widescreen e 60 fps dalle patch della community PCSX2 di nemesis2000, Aero_ e asasega – grazie! Generazione del "
     L"codice con LLVM (Apache 2.0 con eccezioni LLVM). L'emulatore Play! (BSD 2-Clause) è stato un riferimento durante lo "
     L"sviluppo; niente di esso è nel gioco nativo.\n"
     L"Facoltativo, non incluso: Texture HD può usare Real-ESRGAN (BSD 3-Clause, Xintao Wang), realesrgan-ncnn-vulkan (MIT) e ncnn (BSD 3-Clause, Tencent) se li installi tu. Licenze: THIRD_PARTY_NOTICES.md."},
    {L"Not affiliated with, sponsored by or endorsed by Electronic Arts or Sony. Need for Speed and Hot Pursuit 2 are "
     L"trademarks of Electronic Arts Inc.; PlayStation is a trademark of Sony Interactive Entertainment.",
     L"Sin relación con Electronic Arts ni Sony, ni patrocinado ni respaldado por ellas. Need for Speed y Hot Pursuit 2 son "
     L"marcas de Electronic Arts Inc.; PlayStation es una marca de Sony Interactive Entertainment.",
     L"Sem vínculo com a Electronic Arts ou a Sony, nem patrocinado ou endossado por elas. Need for Speed e Hot Pursuit 2 são "
     L"marcas da Electronic Arts Inc.; PlayStation é uma marca da Sony Interactive Entertainment.",
     L"Ni affilié à Electronic Arts ou Sony, ni sponsorisé ou approuvé par eux. Need for Speed et Hot Pursuit 2 sont des "
     L"marques d'Electronic Arts Inc. ; PlayStation est une marque de Sony Interactive Entertainment.",
     L"Nicht mit Electronic Arts oder Sony verbunden und nicht von ihnen gesponsert oder unterstützt. Need for Speed und Hot "
     L"Pursuit 2 sind Marken von Electronic Arts Inc.; PlayStation ist eine Marke von Sony Interactive Entertainment.",
     L"Non affiliato, sponsorizzato o approvato da Electronic Arts o Sony. Need for Speed e Hot Pursuit 2 sono marchi di "
     L"Electronic Arts Inc.; PlayStation è un marchio di Sony Interactive Entertainment."},
    {L"Project Page", L"Página del proyecto", L"Página do projeto", L"Page du projet", L"Projektseite", L"Pagina del progetto"},
    {L"Getting Started", L"Primeros pasos", L"Primeiros passos", L"Bien démarrer", L"Erste Schritte", L"Per iniziare"},
    {L"HotPursuit2PC {0}  ·  MIT license", L"HotPursuit2PC {0}  ·  licencia MIT", L"HotPursuit2PC {0}  ·  licença MIT",
     L"HotPursuit2PC {0}  ·  licence MIT", L"HotPursuit2PC {0}  ·  MIT-Lizenz", L"HotPursuit2PC {0}  ·  licenza MIT"},
    // ---- setup ----
    {L"Disc", L"Disco", L"Disco", L"Disque", L"Disc", L"Disco"},
    {L"Check", L"Comprobar", L"Verificar", L"Vérifier", L"Prüfen", L"Verifica"},
    {L"Prepare", L"Preparar", L"Preparar", L"Préparer", L"Vorbereiten", L"Prepara"},
    {L"Ready", L"Listo", L"Pronto", L"Prêt", L"Fertig", L"Pronto"},
    {L"Welcome!", L"¡Hola!", L"Olá!", L"Bienvenue !", L"Willkommen!", L"Ciao!"},
    {L"Let's get Hot Pursuit 2 ready to race on this PC. It takes a few minutes, just once.\n\nYou'll need your own disc of "
     L"the North American release (SLUS-20362) - in a DVD drive, or as an .iso image of your disc. Its files are copied and "
     L"checked, then the game's program is translated for your processor. Nothing is downloaded.",
     L"Vamos a dejar Hot Pursuit 2 listo para correr en este PC. Lleva unos minutos, solo una vez.\n\nNecesitas tu propio "
     L"disco de la edición norteamericana (SLUS-20362), en una unidad de DVD o como imagen .iso de tu disco. Sus archivos se "
     L"copian y se comprueban, y luego el programa del juego se traduce para tu procesador. No se descarga nada.",
     L"Vamos deixar Hot Pursuit 2 pronto para correr neste PC. Leva alguns minutos, só uma vez.\n\nVocê precisa do seu "
     L"próprio disco da edição norte-americana (SLUS-20362), num drive de DVD ou como imagem .iso do seu disco. Os arquivos "
     L"são copiados e verificados, e depois o programa do jogo é traduzido para o seu processador. Nada é baixado.",
     L"Préparons Hot Pursuit 2 pour la course sur ce PC. Cela prend quelques minutes, une seule fois.\n\nIl vous faut votre "
     L"propre disque de l'édition nord-américaine (SLUS-20362), dans un lecteur DVD ou en image .iso de votre disque. Ses "
     L"fichiers sont copiés et vérifiés, puis le programme du jeu est traduit pour votre processeur. Rien n'est téléchargé.",
     L"Machen wir Hot Pursuit 2 auf diesem PC rennbereit. Das dauert ein paar Minuten, nur einmal.\n\nDu brauchst deine "
     L"eigene Disc der nordamerikanischen Ausgabe (SLUS-20362) – im DVD-Laufwerk oder als .iso-Abbild deiner Disc. Ihre "
     L"Dateien werden kopiert und geprüft, dann wird das Spielprogramm für deinen Prozessor übersetzt. Nichts wird heruntergeladen.",
     L"Prepariamo Hot Pursuit 2 per correre su questo PC. Ci vogliono pochi minuti, una volta sola.\n\nTi serve il tuo disco "
     L"dell'edizione nordamericana (SLUS-20362), in un lettore DVD o come immagine .iso del tuo disco. I file vengono copiati "
     L"e verificati, poi il programma del gioco viene tradotto per il tuo processore. Non si scarica nulla."},
    {L"Let's Go", L"¡Vamos!", L"Vamos lá", L"C'est parti", L"Los geht's", L"Andiamo"},
    {L"Your Disc", L"Tu disco", L"Seu disco", L"Votre disque", L"Deine Disc", L"Il tuo disco"},
    {L"Insert your disc and it shows up here by itself. Already have an image of it? Select the .iso file: it is read as it is, "
     L"with no need to mount it.",
     L"Mete tu disco y aparece aquí solo. ¿Ya tienes una imagen? Selecciona el archivo .iso: se lee tal cual, sin necesidad de "
     L"montarlo.",
     L"Coloque seu disco e ele aparece aqui sozinho. Já tem uma imagem dele? Selecione o arquivo .iso: ele é lido como está, sem "
     L"precisar montá-lo.",
     L"Insérez votre disque et il apparaît ici tout seul. Vous avez déjà une image ? Sélectionnez le fichier .iso : il est lu "
     L"tel quel, sans besoin de le monter.",
     L"Leg deine Disc ein, und sie erscheint hier von selbst. Schon ein Abbild davon? Wähle die .iso-Datei: Sie wird direkt "
     L"gelesen, ohne sie einbinden zu müssen.",
     L"Inserisci il disco e comparirà qui da solo. Hai già un'immagine? Seleziona il file .iso: viene letto così com'è, senza "
     L"bisogno di montarlo."},
    {L"Select an .iso file...", L"Seleccionar archivo .iso...", L"Selecionar arquivo .iso...", L"Sélectionner un fichier .iso...",
     L".iso-Datei auswählen...", L"Seleziona un file .iso..."},
    {L"Last image: {0}", L"Última imagen: {0}", L"Última imagem: {0}", L"Dernière image : {0}", L"Letztes Abbild: {0}",
     L"Ultima immagine: {0}"},
    {L"Disc images", L"Imágenes de disco", L"Imagens de disco", L"Images de disque", L"Disc-Abbilder", L"Immagini disco"},
    {L"All files", L"Todos los archivos", L"Todos os arquivos", L"Tous les fichiers", L"Alle Dateien", L"Tutti i file"},
    {L"Your Hot Pursuit 2 disc image (.iso)", L"La imagen de tu disco de Hot Pursuit 2 (.iso)",
     L"A imagem do seu disco de Hot Pursuit 2 (.iso)", L"L'image de votre disque Hot Pursuit 2 (.iso)",
     L"Das Abbild deiner Hot-Pursuit-2-Disc (.iso)", L"L'immagine del tuo disco di Hot Pursuit 2 (.iso)"},
    {L"Reading the disc image", L"Leyendo la imagen de disco", L"Lendo a imagem de disco", L"Lecture de l'image de disque",
     L"Disc-Abbild wird gelesen", L"Lettura dell'immagine del disco"},
    {L"The image {0} could not be opened or read.", L"No se pudo abrir o leer la imagen {0}.",
     L"Não foi possível abrir ou ler a imagem {0}.", L"L'image {0} n'a pas pu être ouverte ou lue.",
     L"Das Abbild {0} konnte nicht geöffnet oder gelesen werden.", L"Impossibile aprire o leggere l'immagine {0}."},
    {L"Reading {0} from the image failed. The image is damaged or incomplete.",
     L"Falló la lectura de {0} en la imagen. La imagen está dañada o incompleta.",
     L"Falha ao ler {0} da imagem. A imagem está danificada ou incompleta.",
     L"La lecture de {0} dans l'image a échoué. L'image est endommagée ou incomplète.",
     L"Das Lesen von {0} aus dem Abbild ist fehlgeschlagen. Das Abbild ist beschädigt oder unvollständig.",
     L"Lettura di {0} dall'immagine non riuscita. L'immagine è danneggiata o incompleta."},
    {L"This file is not a disc image (no ISO 9660 volume found). Choose the .iso of your Hot Pursuit 2 disc.",
     L"Este archivo no es una imagen de disco (no hay volumen ISO 9660). Elige el .iso de tu disco de Hot Pursuit 2.",
     L"Este arquivo não é uma imagem de disco (nenhum volume ISO 9660). Escolha o .iso do seu disco de Hot Pursuit 2.",
     L"Ce fichier n'est pas une image de disque (aucun volume ISO 9660). Choisissez le .iso de votre disque Hot Pursuit 2.",
     L"Diese Datei ist kein Disc-Abbild (kein ISO-9660-Volume gefunden). Wähle die .iso deiner Hot-Pursuit-2-Disc.",
     L"Questo file non è un'immagine di disco (nessun volume ISO 9660). Scegli l'.iso del tuo disco di Hot Pursuit 2."},
    {L"The image is damaged or incomplete (its file table points outside the file). Dump the disc again.",
     L"La imagen está dañada o incompleta (su tabla de archivos apunta fuera del fichero). Vuelve a volcar el disco.",
     L"A imagem está danificada ou incompleta (sua tabela de arquivos aponta para fora do arquivo). Faça o dump do disco de novo.",
     L"L'image est endommagée ou incomplète (sa table des fichiers pointe hors du fichier). Refaites l'image du disque.",
     L"Das Abbild ist beschädigt oder unvollständig (seine Dateitabelle zeigt über das Dateiende hinaus). Erstelle das Abbild neu.",
     L"L'immagine è danneggiata o incompleta (la sua tabella dei file punta fuori dal file). Crea di nuovo l'immagine del disco."},
    {L"This image is not a PlayStation 2 disc (SYSTEM.CNF is missing).",
     L"Esta imagen no es un disco de PlayStation 2 (falta SYSTEM.CNF).", L"Esta imagem não é um disco de PlayStation 2 (falta SYSTEM.CNF).",
     L"Cette image n'est pas un disque PlayStation 2 (SYSTEM.CNF manquant).",
     L"Dieses Abbild ist keine PlayStation-2-Disc (SYSTEM.CNF fehlt).", L"Questa immagine non è un disco PlayStation 2 (manca SYSTEM.CNF)."},
    {L"The image does not hold the game's program (SLUS_203.62): it is damaged or incomplete.",
     L"La imagen no contiene el programa del juego (SLUS_203.62): está dañada o incompleta.",
     L"A imagem não contém o programa do jogo (SLUS_203.62): está danificada ou incompleta.",
     L"L'image ne contient pas le programme du jeu (SLUS_203.62) : elle est endommagée ou incomplète.",
     L"Das Abbild enthält das Spielprogramm (SLUS_203.62) nicht: Es ist beschädigt oder unvollständig.",
     L"L'immagine non contiene il programma del gioco (SLUS_203.62): è danneggiata o incompleta."},
    {L"Writing {0} failed. Is there enough free space in the game folder?",
     L"Falló la escritura de {0}. ¿Hay espacio libre suficiente en la carpeta del juego?",
     L"Falha ao gravar {0}. Há espaço livre suficiente na pasta do jogo?",
     L"L'écriture de {0} a échoué. Y a-t-il assez d'espace libre dans le dossier du jeu ?",
     L"Das Schreiben von {0} ist fehlgeschlagen. Ist genug Speicherplatz im Spielordner frei?",
     L"Scrittura di {0} non riuscita. C'è abbastanza spazio libero nella cartella del gioco?"},
    {L"Not enough free space in the game folder: {0} are needed.", L"No hay espacio libre suficiente en la carpeta del juego: hacen falta {0}.",
     L"Não há espaço livre suficiente na pasta do jogo: são necessários {0}.",
     L"Pas assez d'espace libre dans le dossier du jeu : {0} sont nécessaires.",
     L"Nicht genug freier Speicherplatz im Spielordner: {0} werden benötigt.",
     L"Spazio libero insufficiente nella cartella del gioco: servono {0}."},
    {L"Copy from {0}", L"Copiar desde {0}", L"Copiar de {0}", L"Copier depuis {0}", L"Kopieren von {0}", L"Copia da {0}"},
    {L"Your disc or a mounted .iso", L"Tu disco o una .iso montada", L"Seu disco ou uma .iso montada", L"Votre disque ou une .iso montée",
     L"Deine Disc oder eine eingebundene .iso", L"Il tuo disco o una .iso montata"},
    {L"A removable drive", L"Una unidad extraíble", L"Uma unidade removível", L"Un lecteur amovible", L"Ein Wechseldatenträger",
     L"Un'unità rimovibile"},
    {L"{0}  ·  copies {1} to the game folder (recommended)", L"{0}  ·  copia {1} a la carpeta del juego (recomendado)",
     L"{0}  ·  copia {1} para a pasta do jogo (recomendado)", L"{0}  ·  copie {1} dans le dossier du jeu (recommandé)",
     L"{0}  ·  kopiert {1} in den Spielordner (empfohlen)", L"{0}  ·  copia {1} nella cartella del gioco (consigliato)"},
    {L"Looking for the disc in your drives...", L"Buscando el disco en tus unidades...", L"Procurando o disco nas suas unidades...",
     L"Recherche du disque dans vos lecteurs...", L"Suche die Disc in deinen Laufwerken...", L"Cerco il disco nelle tue unità..."},
    {L"Choose a Folder With the Disc's Files...", L"Elegir una carpeta con los archivos del disco...",
     L"Escolher uma pasta com os arquivos do disco...", L"Choisir un dossier avec les fichiers du disque...",
     L"Ordner mit den Dateien der Disc wählen...", L"Scegli una cartella con i file del disco..."},
    {L"Copying Your Disc", L"Copiando tu disco", L"Copiando seu disco", L"Copie de votre disque", L"Deine Disc wird kopiert",
     L"Copia del tuo disco"},
    {L"The files go to the game folder, so the disc doesn't have to stay in the drive.",
     L"Los archivos van a la carpeta del juego, así el disco no tiene que quedarse en la unidad.",
     L"Os arquivos vão para a pasta do jogo, assim o disco não precisa ficar no drive.",
     L"Les fichiers vont dans le dossier du jeu : le disque n'a pas besoin de rester dans le lecteur.",
     L"Die Dateien kommen in den Spielordner, damit die Disc nicht im Laufwerk bleiben muss.",
     L"I file vanno nella cartella del gioco, così il disco non deve restare nel lettore."},
    {L"Checking the Files", L"Comprobando los archivos", L"Verificando os arquivos", L"Vérification des fichiers", L"Dateien werden geprüft",
     L"Controllo dei file"},
    {L"Every file is compared with the original disc, so the game runs exactly as it should.",
     L"Cada archivo se compara con el disco original, para que el juego funcione exactamente como debe.",
     L"Cada arquivo é comparado com o disco original, para o jogo rodar exatamente como deve.",
     L"Chaque fichier est comparé au disque d'origine, pour que le jeu tourne exactement comme il faut.",
     L"Jede Datei wird mit der Original-Disc verglichen, damit das Spiel genau so läuft, wie es soll.",
     L"Ogni file viene confrontato con il disco originale, così il gioco funziona esattamente come deve."},
    {L"Preparing the Game", L"Preparando el juego", L"Preparando o jogo", L"Préparation du jeu", L"Das Spiel wird vorbereitet",
     L"Preparazione del gioco"},
    {L"The game's program is translated into code for your processor. This takes about a minute and only happens again "
     L"after an update.",
     L"El programa del juego se traduce a código para tu procesador. Tarda un minuto aprox. y solo se repite tras una "
     L"actualización.",
     L"O programa do jogo é traduzido para código do seu processador. Leva cerca de um minuto e só se repete depois de uma "
     L"atualização.",
     L"Le programme du jeu est traduit en code pour votre processeur. Cela prend environ une minute et ne se refait qu'après "
     L"une mise à jour.",
     L"Das Spielprogramm wird in Code für deinen Prozessor übersetzt. Das dauert etwa eine Minute und passiert erst nach "
     L"einem Update wieder.",
     L"Il programma del gioco viene tradotto in codice per il tuo processore. Ci vuole circa un minuto e si ripete solo dopo "
     L"un aggiornamento."},
    {L"Try Again", L"Reintentar", L"Tentar de novo", L"Réessayer", L"Nochmal versuchen", L"Riprova"},
    {L"Ready to Race!", L"¡Listo para correr!", L"Pronto para correr!", L"Prêt à courir !", L"Bereit zum Rennen!", L"Pronto a correre!"},
    {L"Everything is in place. You can change any of this later in the launcher.",
     L"Todo está listo. Puedes cambiar cualquier cosa luego en el launcher.", L"Tudo pronto. Você pode mudar qualquer coisa depois no launcher.",
     L"Tout est en place. Vous pourrez tout changer plus tard dans le lanceur.", L"Alles bereit. Du kannst später alles im Launcher ändern.",
     L"Tutto pronto. Puoi cambiare qualsiasi cosa più tardi nel launcher."},
    {L"Disc checked: North America, SLUS-20362", L"Disco comprobado: Norteamérica, SLUS-20362", L"Disco verificado: América do Norte, SLUS-20362",
     L"Disque vérifié : Amérique du Nord, SLUS-20362", L"Disc geprüft: Nordamerika, SLUS-20362", L"Disco verificato: Nord America, SLUS-20362"},
    {L"Game prepared for your processor", L"Juego preparado para tu procesador", L"Jogo preparado para o seu processador",
     L"Jeu préparé pour votre processeur", L"Spiel für deinen Prozessor vorbereitet", L"Gioco preparato per il tuo processore"},
    {L"Picture quality: {0}, {1} fps, {2}, {3}", L"Calidad de imagen: {0}, {1} fps, {2}, {3}", L"Qualidade de imagem: {0}, {1} fps, {2}, {3}",
     L"Qualité d'image : {0}, {1} fps, {2}, {3}", L"Bildqualität: {0}, {1} fps, {2}, {3}", L"Qualità immagine: {0}, {1} fps, {2}, {3}"},
    {L"full screen", L"pantalla completa", L"tela cheia", L"plein écran", L"Vollbild", L"schermo intero"},
    {L"in a window", L"en ventana", L"em janela", L"en fenêtre", L"im Fenster", L"in finestra"},
    {L"Play Now", L"Jugar ahora", L"Jogar agora", L"Jouer maintenant", L"Jetzt spielen", L"Gioca ora"},
    {L"Open the Launcher", L"Abrir el launcher", L"Abrir o launcher", L"Ouvrir le lanceur", L"Launcher öffnen", L"Apri il launcher"},
    // ---- disc checks and job messages ----
    {L"The folder was not found.", L"No se encontró la carpeta.", L"A pasta não foi encontrada.", L"Le dossier est introuvable.",
     L"Der Ordner wurde nicht gefunden.", L"La cartella non è stata trovata."},
    {L"This folder does not hold the contents of a PlayStation 2 disc (SYSTEM.CNF is missing).",
     L"Esta carpeta no contiene un disco de PlayStation 2 (falta SYSTEM.CNF).", L"Esta pasta não contém um disco de PlayStation 2 (falta SYSTEM.CNF).",
     L"Ce dossier ne contient pas un disque PlayStation 2 (SYSTEM.CNF manquant).",
     L"Dieser Ordner enthält keine PlayStation-2-Disc (SYSTEM.CNF fehlt).", L"Questa cartella non contiene un disco PlayStation 2 (manca SYSTEM.CNF)."},
    {L"SLUS_203.62 is missing: this is not the North American Hot Pursuit 2 disc.",
     L"Falta SLUS_203.62: este no es el disco norteamericano de Hot Pursuit 2.", L"Falta SLUS_203.62: este não é o disco norte-americano de Hot Pursuit 2.",
     L"SLUS_203.62 manque : ce n'est pas le disque nord-américain de Hot Pursuit 2.",
     L"SLUS_203.62 fehlt: Das ist nicht die nordamerikanische Hot-Pursuit-2-Disc.",
     L"Manca SLUS_203.62: questo non è il disco nordamericano di Hot Pursuit 2."},
    {L"This disc is {0}. Only the North American release (SLUS-20362) is supported.",
     L"Este disco es {0}. Solo es compatible la edición norteamericana (SLUS-20362).",
     L"Este disco é {0}. Só a edição norte-americana (SLUS-20362) é compatível.",
     L"Ce disque est {0}. Seule l'édition nord-américaine (SLUS-20362) est prise en charge.",
     L"Diese Disc ist {0}. Nur die nordamerikanische Ausgabe (SLUS-20362) wird unterstützt.",
     L"Questo disco è {0}. È supportata solo l'edizione nordamericana (SLUS-20362)."},
    {L"The NFSHP2 folder is missing: the copy of the disc is incomplete.", L"Falta la carpeta NFSHP2: la copia del disco está incompleta.",
     L"Falta a pasta NFSHP2: a cópia do disco está incompleta.", L"Le dossier NFSHP2 manque : la copie du disque est incomplète.",
     L"Der Ordner NFSHP2 fehlt: Die Kopie der Disc ist unvollständig.", L"Manca la cartella NFSHP2: la copia del disco è incompleta."},
    {L"SLUS_203.62 is not the supported version (another edition or a damaged copy).",
     L"SLUS_203.62 no es la versión compatible (otra edición o una copia dañada).",
     L"SLUS_203.62 não é a versão compatível (outra edição ou cópia danificada).",
     L"SLUS_203.62 n'est pas la version prise en charge (autre édition ou copie endommagée).",
     L"SLUS_203.62 ist nicht die unterstützte Version (andere Ausgabe oder beschädigte Kopie).",
     L"SLUS_203.62 non è la versione supportata (altra edizione o copia danneggiata)."},
    {L"Copy cancelled.", L"Copia cancelada.", L"Cópia cancelada.", L"Copie annulée.", L"Kopieren abgebrochen.", L"Copia annullata."},
    {L"Check cancelled.", L"Comprobación cancelada.", L"Verificação cancelada.", L"Vérification annulée.", L"Prüfung abgebrochen.",
     L"Verifica annullata."},
    {L"Cancelled.", L"Cancelado.", L"Cancelado.", L"Annulé.", L"Abgebrochen.", L"Annullato."},
    {L"{0} is missing from the disc folder.", L"Falta {0} en la carpeta del disco.", L"Falta {0} na pasta do disco.",
     L"{0} manque dans le dossier du disque.", L"{0} fehlt im Disc-Ordner.", L"Manca {0} nella cartella del disco."},
    {L"{0} has the wrong size: the copy is incomplete or damaged.", L"{0} tiene un tamaño incorrecto: la copia está incompleta o dañada.",
     L"{0} tem o tamanho errado: a cópia está incompleta ou danificada.", L"{0} n'a pas la bonne taille : la copie est incomplète ou endommagée.",
     L"{0} hat die falsche Größe: Die Kopie ist unvollständig oder beschädigt.", L"{0} ha la dimensione sbagliata: la copia è incompleta o danneggiata."},
    {L"{0} could not be read.", L"No se pudo leer {0}.", L"Não foi possível ler {0}.", L"Impossible de lire {0}.",
     L"{0} konnte nicht gelesen werden.", L"Impossibile leggere {0}."},
    {L"{0} differs from the original disc: copy the disc again.", L"{0} no coincide con el disco original: copia el disco de nuevo.",
     L"{0} difere do disco original: copie o disco de novo.", L"{0} diffère du disque d'origine : copiez à nouveau le disque.",
     L"{0} weicht von der Original-Disc ab: Kopiere die Disc erneut.", L"{0} è diverso dal disco originale: copia di nuovo il disco."},
    {L"Preparing the game failed: {0} (details in prepare.log)", L"Falló la preparación del juego: {0} (detalles en prepare.log)",
     L"A preparação do jogo falhou: {0} (detalhes em prepare.log)", L"La préparation du jeu a échoué : {0} (détails dans prepare.log)",
     L"Die Vorbereitung des Spiels ist fehlgeschlagen: {0} (Details in prepare.log)",
     L"Preparazione del gioco non riuscita: {0} (dettagli in prepare.log)"},
    // ---- performance presets ----
    {L"Performance Preset", L"Perfil de rendimiento", L"Perfil de desempenho", L"Profil de performance", L"Leistungsprofil", L"Profilo prestazioni"},
    {L"Minimum", L"Mínimo", L"Mínimo", L"Minimum", L"Minimum", L"Minimo"},
    {L"Ultra", L"Ultra", L"Ultra", L"Ultra", L"Ultra", L"Ultra"},
    {L"Sets resolution, frame rate, filtering and the texture pack's quality together for a kind of PC. Minimum suits two-core PCs "
     L"and older graphics, Ultra needs a fast graphics card. The diamond marks what suits this PC; changing any option below by hand "
     L"shows Custom.",
     L"Ajusta a la vez resolución, fotogramas, filtros y calidad del paquete de texturas para cada tipo de PC. Mínimo sirve para PC de dos "
     L"núcleos y gráficos antiguos; Ultra necesita una tarjeta gráfica potente. El rombo marca lo que conviene a este PC; si cambias una "
     L"opción de abajo a mano aparece Personalizado.",
     L"Ajusta de uma vez resolução, taxa de quadros, filtros e qualidade do pacote de texturas para cada tipo de PC. Mínimo serve para PCs "
     L"de dois núcleos e vídeo antigo; Ultra exige uma placa de vídeo potente. O losango marca o que serve a este PC; se você mudar uma "
     L"opção abaixo à mão, aparece Personalizado.",
     L"Règle ensemble la résolution, la fréquence d'images, les filtres et la qualité du pack de textures pour un type de PC. Minimum convient "
     L"aux PC à deux cœurs et aux cartes anciennes, Ultra demande une carte graphique rapide. Le losange indique ce qui convient à ce PC ; "
     L"modifier une option ci-dessous à la main affiche Personnalisé.",
     L"Stellt Auflösung, Bildrate, Filter und die Qualität des Texturpakets zusammen für eine PC-Klasse ein. Minimum passt zu PCs mit zwei "
     L"Kernen und älterer Grafik, Ultra braucht eine schnelle Grafikkarte. Die Raute zeigt, was zu diesem PC passt; wer unten eine Option "
     L"von Hand ändert, sieht Eigene.",
     L"Imposta insieme risoluzione, frequenza dei fotogrammi, filtri e qualità del pacchetto di texture per un tipo di PC. Minimo va bene per "
     L"PC a due core e grafica datata, Ultra richiede una scheda video veloce. Il rombo indica ciò che si adatta a questo PC; cambiando a mano "
     L"un'opzione qui sotto compare Personalizzata."},
    {L"{0}: your graphics card is below Direct3D 11", L"{0}: tu tarjeta gráfica no llega a Direct3D 11",
     L"{0}: sua placa de vídeo não chega ao Direct3D 11", L"{0} : votre carte graphique n'atteint pas Direct3D 11",
     L"{0}: Deine Grafikkarte erreicht Direct3D 11 nicht", L"{0}: la tua scheda video non arriva a Direct3D 11"},
    {L"{0}: your graphics card has {1} MB of video memory", L"{0}: tu tarjeta gráfica tiene {1} MB de memoria de vídeo",
     L"{0}: sua placa de vídeo tem {1} MB de memória de vídeo", L"{0} : votre carte graphique a {1} Mo de mémoire vidéo",
     L"{0}: Deine Grafikkarte hat {1} MB Grafikspeicher", L"{0}: la tua scheda video ha {1} MB di memoria video"},
    {L"{0}: your processor has {1} cores", L"{0}: tu procesador tiene {1} núcleos", L"{0}: seu processador tem {1} núcleos",
     L"{0} : votre processeur a {1} cœurs", L"{0}: Dein Prozessor hat {1} Kerne", L"{0}: il tuo processore ha {1} core"},
    {L"{0}: your PC has {1} GB of memory", L"{0}: tu PC tiene {1} GB de memoria", L"{0}: seu PC tem {1} GB de memória",
     L"{0} : votre PC a {1} Go de mémoire", L"{0}: Dein PC hat {1} GB Arbeitsspeicher", L"{0}: il tuo PC ha {1} GB di memoria"},
    // ---- graphics hardware (L11) ----
    {L"Need for Speed: Hot Pursuit 2 - graphics", L"Need for Speed: Hot Pursuit 2 - gráficos", L"Need for Speed: Hot Pursuit 2 - gráficos",
     L"Need for Speed: Hot Pursuit 2 - graphismes", L"Need for Speed: Hot Pursuit 2 - Grafik", L"Need for Speed: Hot Pursuit 2 - grafica"},
    {L"No Direct3D 11 graphics device was found. The game will run on the software renderer at the original resolution, which can be slow. "
     L"Updating the graphics driver may help.",
     L"No se encontró ningún dispositivo gráfico Direct3D 11. El juego usará el renderizador por software a la resolución original, que puede ir lento. "
     L"Actualizar el controlador de la tarjeta gráfica puede ayudar.",
     L"Nenhum dispositivo gráfico Direct3D 11 foi encontrado. O jogo usará o renderizador por software na resolução original, que pode ser lento. "
     L"Atualizar o driver da placa de vídeo pode ajudar.",
     L"Aucun périphérique graphique Direct3D 11 n'a été trouvé. Le jeu utilisera le rendu logiciel à la résolution d'origine, ce qui peut être lent. "
     L"Mettre à jour le pilote graphique peut aider.",
     L"Es wurde kein Direct3D-11-Grafikgerät gefunden. Das Spiel läuft mit dem Software-Renderer in der Originalauflösung, was langsam sein kann. "
     L"Ein Update des Grafiktreibers kann helfen.",
     L"Non è stato trovato nessun dispositivo grafico Direct3D 11. Il gioco userà il renderer software alla risoluzione originale, che può essere lento. "
     L"Aggiornare il driver della scheda video può aiutare."},
    {L"This PC's graphics card only supports Direct3D {0}; the game needs Direct3D 11.0. It will run on the software renderer at the original "
     L"resolution, which can be slow. Updating the graphics driver may help.",
     L"La tarjeta gráfica de este PC solo admite Direct3D {0}; el juego necesita Direct3D 11.0. Usará el renderizador por software a la resolución "
     L"original, que puede ir lento. Actualizar el controlador de la tarjeta gráfica puede ayudar.",
     L"A placa de vídeo deste PC só oferece suporte a Direct3D {0}; o jogo precisa de Direct3D 11.0. Ele usará o renderizador por software na "
     L"resolução original, que pode ser lento. Atualizar o driver da placa de vídeo pode ajudar.",
     L"La carte graphique de ce PC ne prend en charge que Direct3D {0} ; le jeu a besoin de Direct3D 11.0. Il utilisera le rendu logiciel à la "
     L"résolution d'origine, ce qui peut être lent. Mettre à jour le pilote graphique peut aider.",
     L"Die Grafikkarte dieses PCs unterstützt nur Direct3D {0}; das Spiel braucht Direct3D 11.0. Es läuft mit dem Software-Renderer in der "
     L"Originalauflösung, was langsam sein kann. Ein Update des Grafiktreibers kann helfen.",
     L"La scheda video di questo PC supporta solo Direct3D {0}; il gioco richiede Direct3D 11.0. Userà il renderer software alla risoluzione "
     L"originale, che può essere lento. Aggiornare il driver della scheda video può aiutare."},
    {L"The game ended without a message (it may have crashed).", L"El juego terminó sin mensaje (puede que se haya colgado).",
     L"O jogo terminou sem mensagem (pode ter travado).", L"Le jeu s'est terminé sans message (il a peut-être planté).",
     L"Das Spiel endete ohne Meldung (vielleicht abgestürzt).", L"Il gioco si è chiuso senza messaggi (potrebbe essersi bloccato)."},
    // ---- scale and memory (ADR 0025) ----
    {L"Scale and Memory", L"Escala y memoria", L"Escala e memória", L"Échelle et mémoire", L"Skalierung und Speicher", L"Scala e memoria"},
    {L"HD Scale", L"Escala HD", L"Escala HD", L"Échelle HD", L"HD-Skalierung", L"Scala HD"},
    {L"Video Memory", L"Memoria de vídeo", L"Memória de vídeo", L"Mémoire vidéo", L"Videospeicher", L"Memoria video"},
    {L"RAM Caches", L"Cachés de RAM", L"Caches de RAM", L"Caches RAM", L"RAM-Caches", L"Cache RAM"},
    {L"Internal resolution {0}x  ·  {1} fps  ·  {2}", L"Resolución interna {0}x  ·  {1} fps  ·  {2}", L"Resolução interna {0}x  ·  {1} fps  ·  {2}",
     L"Résolution interne {0}x  ·  {1} i/s  ·  {2}", L"Interne Auflösung {0}x  ·  {1} fps  ·  {2}", L"Risoluzione interna {0}x  ·  {1} fps  ·  {2}"},
    {L"HD textures {0}  ·  VRAM {1}", L"Texturas HD {0}  ·  VRAM {1}", L"Texturas HD {0}  ·  VRAM {1}", L"Textures HD {0}  ·  VRAM {1}",
     L"HD-Texturen {0}  ·  VRAM {1}", L"Texture HD {0}  ·  VRAM {1}"},
    {L"off", L"desactivadas", L"desativadas", L"désactivées", L"aus", L"disattivate"},
    {L"Auto ({0})", L"Auto ({0})", L"Auto ({0})", L"Auto ({0})", L"Auto ({0})", L"Auto ({0})"},
    {L"(last race: {0}x, lowered automatically)", L"(última carrera: {0}x, bajada automáticamente)", L"(última corrida: {0}x, reduzida automaticamente)",
     L"(dernière course : {0}x, baissée automatiquement)", L"(letztes Rennen: {0}x, automatisch gesenkt)", L"(ultima gara: {0}x, abbassata automaticamente)"},
    {L"Video: Auto = {0}, up to {1}", L"Vídeo: Auto = {0}, hasta {1}", L"Vídeo: Auto = {0}, até {1}", L"Vidéo : Auto = {0}, jusqu'à {1}",
     L"Video: Auto = {0}, bis {1}", L"Video: Auto = {0}, fino a {1}"},
    {L"RAM: Auto = {0}, up to {1}", L"RAM: Auto = {0}, hasta {1}", L"RAM: Auto = {0}, até {1}", L"RAM : Auto = {0}, jusqu'à {1}",
     L"RAM: Auto = {0}, bis {1}", L"RAM: Auto = {0}, fino a {1}"},
    {L"The pack in the folder is {0}x.", L"El paquete de la carpeta es {0}x.", L"O pacote da pasta é {0}x.", L"Le pack du dossier est en {0}x.",
     L"Das Paket im Ordner ist {0}x.", L"Il pacchetto nella cartella è {0}x."},
    {L"No pack made yet.", L"Aún no hay paquete.", L"Ainda não há pacote.", L"Aucun pack pour l'instant.", L"Noch kein Paket erstellt.", L"Nessun pacchetto ancora."},
    {L"8x: {0}", L"8x: {0}", L"8x: {0}", L"8x : {0}", L"8x: {0}", L"8x: {0}"},
    {L"needs 6 GB video memory", L"necesita 6 GB de memoria de vídeo", L"precisa de 6 GB de memória de vídeo", L"demande 6 Go de mémoire vidéo",
     L"braucht 6 GB Videospeicher", L"richiede 6 GB di memoria video"},
    {L"needs Direct3D 11", L"necesita Direct3D 11", L"precisa de Direct3D 11", L"demande Direct3D 11", L"braucht Direct3D 11", L"richiede Direct3D 11"},
    {L"needs 20 GB free disk", L"necesita 20 GB libres en disco", L"precisa de 20 GB livres em disco", L"demande 20 Go libres sur le disque",
     L"braucht 20 GB freien Speicher", L"richiede 20 GB liberi su disco"},
    {L"Make Again at {0}x", L"Crear de nuevo a {0}x", L"Criar de novo a {0}x", L"Refaire en {0}x", L"Erneut mit {0}x erstellen", L"Rifai a {0}x"},
    {L"Make HD Textures again at {0}x? Older files go to textures\archive. Press the button again to confirm.",
     L"¿Crear las texturas HD de nuevo a {0}x? Los archivos anteriores pasan a textures\archive. Pulsa el botón otra vez para confirmar.",
     L"Criar as texturas HD de novo a {0}x? Os arquivos antigos vão para textures\archive. Pressione o botão de novo para confirmar.",
     L"Refaire les textures HD en {0}x ? Les anciens fichiers vont dans textures\archive. Appuyez de nouveau sur le bouton pour confirmer.",
     L"HD-Texturen erneut mit {0}x erstellen? Ältere Dateien kommen nach textures\archive. Zum Bestätigen die Taste erneut drücken.",
     L"Rifare le texture HD a {0}x? I file precedenti vanno in textures\archive. Premi di nuovo il pulsante per confermare."},
    // ---- HD textures without Collect (ADR 0026) ----
    {L"Choose how HD textures are made: from your disc (before playing), in real time, or both.",
     L"Elige cómo se crean las texturas HD: desde tu disco (antes de jugar), en tiempo real, o ambas.",
     L"Escolha como as texturas HD são criadas: a partir do disco (antes de jogar), em tempo real, ou ambos.",
     L"Choisissez comment les textures HD sont créées : depuis votre disque (avant de jouer), en temps réel, ou les deux.",
     L"Wähle, wie die HD-Texturen entstehen: von deiner Disc (vor dem Spielen), in Echtzeit oder beides.",
     L"Scegli come vengono create le texture HD: dal tuo disco (prima di giocare), in tempo reale, o entrambi."},
    {L"Method", L"Método", L"Método", L"Méthode", L"Methode", L"Metodo"},
    {L"From Your Disc", L"Desde tu disco", L"Do seu disco", L"Depuis votre disque", L"Von deiner Disc", L"Dal tuo disco"},
    {L"Real Time", L"Tiempo real", L"Tempo real", L"Temps réel", L"Echtzeit", L"Tempo reale"},
    {L"Both", L"Ambas", L"Ambos", L"Les deux", L"Beides", L"Entrambi"},
    {L"From Your Disc: the HD textures are made before you play, from the textures on your disc. Best quality; nothing to do while racing.",
     L"Desde tu disco: las texturas HD se crean antes de jugar, a partir de las texturas de tu disco. La mejor calidad; nada que hacer durante la carrera.",
     L"Do seu disco: as texturas HD são criadas antes de jogar, a partir das texturas do disco. A melhor qualidade; nada a fazer durante a corrida.",
     L"Depuis votre disque : les textures HD sont créées avant de jouer, à partir des textures de votre disque. Meilleure qualité ; rien à faire pendant la course.",
     L"Von deiner Disc: Die HD-Texturen entstehen vor dem Spielen aus den Texturen deiner Disc. Beste Qualität; im Rennen ist nichts zu tun.",
     L"Dal tuo disco: le texture HD vengono create prima di giocare, dalle texture del tuo disco. Qualità migliore; niente da fare durante la gara."},
    {L"Real Time: the game makes the HD textures while you play, from what it draws. Nothing to wait for; a little processor time, and the quality is a step below the disc method.",
     L"Tiempo real: el juego crea las texturas HD mientras juegas, a partir de lo que dibuja. Sin esperas; algo de procesador y calidad un escalón por debajo del disco.",
     L"Tempo real: o jogo cria as texturas HD enquanto você joga, a partir do que desenha. Sem espera; um pouco de processador e qualidade um degrau abaixo do disco.",
     L"Temps réel : le jeu crée les textures HD pendant la partie, d'après ce qu'il affiche. Rien à attendre ; un peu de processeur, qualité un cran sous le disque.",
     L"Echtzeit: Das Spiel erstellt die HD-Texturen beim Spielen aus dem, was es zeichnet. Kein Warten; etwas Prozessorzeit, und die Qualität liegt eine Stufe unter der Disc-Methode.",
     L"Tempo reale: il gioco crea le texture HD mentre giochi, da ciò che disegna. Niente attesa; un po' di processore, e la qualità è un gradino sotto il metodo del disco."},
    {L"Both: the textures of your disc, made before you play, plus real time for whatever they do not cover.",
     L"Ambas: las texturas de tu disco, creadas antes de jugar, más tiempo real para lo que no cubran.",
     L"Ambos: as texturas do disco, criadas antes de jogar, mais tempo real para o que elas não cobrem.",
     L"Les deux : les textures de votre disque, créées avant de jouer, plus le temps réel pour ce qu'elles ne couvrent pas.",
     L"Beides: die Texturen deiner Disc, vor dem Spielen erstellt, plus Echtzeit für alles, was sie nicht abdecken.",
     L"Entrambi: le texture del tuo disco, create prima di giocare, più il tempo reale per ciò che non coprono."},
    {L"The textures in the folder are {0}x.", L"Las texturas de la carpeta son de {0}x.", L"As texturas da pasta são de {0}x.", L"Les textures du dossier sont en {0}x.", L"Die Texturen im Ordner sind {0}x.", L"Le texture nella cartella sono a {0}x."},
    {L"No HD textures made yet.", L"Aún no hay texturas HD creadas.", L"Ainda não há texturas HD criadas.", L"Aucune texture HD créée pour l'instant.", L"Noch keine HD-Texturen erstellt.", L"Nessuna texture HD creata finora."},
    {L"Real time: made while you play", L"Tiempo real: se crean mientras juegas", L"Tempo real: criadas enquanto você joga", L"Temps réel : créées pendant que vous jouez", L"Echtzeit: entstehen beim Spielen", L"Tempo reale: create mentre giochi"},
    {L"{0} textures from your disc  ·  {1}x", L"{0} texturas de tu disco  ·  {1}x", L"{0} texturas do seu disco  ·  {1}x", L"{0} textures de votre disque  ·  {1}x", L"{0} Texturen von deiner Disc  ·  {1}x", L"{0} texture dal tuo disco  ·  {1}x"},
    {L"not generated for {0}x yet", L"aún sin generar a {0}x", L"ainda não geradas a {0}x", L"pas encore générées en {0}x", L"für {0}x noch nicht erstellt", L"non ancora generate a {0}x"},
    {L"The textures of your disc are read; the HD textures are not made yet", L"Las texturas de tu disco están leídas; las texturas HD aún no se han creado", L"As texturas do disco foram lidas; as texturas HD ainda não foram criadas", L"Les textures de votre disque sont lues ; les textures HD ne sont pas encore créées", L"Die Texturen deiner Disc sind gelesen; die HD-Texturen sind noch nicht erstellt", L"Le texture del disco sono state lette; le texture HD non sono ancora create"},
    {L"Not generated yet", L"Aún sin generar", L"Ainda não geradas", L"Pas encore générées", L"Noch nicht erstellt", L"Non ancora generate"},
    {L"Generate HD Textures", L"Generar texturas HD", L"Gerar texturas HD", L"Générer les textures HD", L"HD-Texturen erzeugen", L"Genera texture HD"},
    {L"Generate Again at {0}x", L"Generar de nuevo a {0}x", L"Gerar de novo a {0}x", L"Générer à nouveau en {0}x", L"Erneut mit {0}x erzeugen", L"Genera di nuovo a {0}x"},
    {L"Clear HD Textures", L"Borrar texturas HD", L"Apagar texturas HD", L"Effacer les textures HD", L"HD-Texturen löschen", L"Elimina texture HD"},
    {L"Press again to delete", L"Pulsa otra vez para borrar", L"Pressione de novo para apagar", L"Appuyez à nouveau pour effacer", L"Zum Löschen erneut drücken", L"Premi di nuovo per eliminare"},
    {L"Delete the HD textures made from your disc and the prepared copy? Generate makes them again. Your own files, screenshots and saves are not touched. Press the button again to confirm.",
     L"¿Borrar las texturas HD creadas desde tu disco y su copia preparada? «Generar» las vuelve a crear. Tus propios archivos, capturas y partidas no se tocan. Pulsa el botón otra vez para confirmar.",
     L"Apagar as texturas HD criadas do seu disco e a cópia preparada? \"Gerar\" as cria de novo. Seus próprios arquivos, capturas e saves não são tocados. Pressione o botão de novo para confirmar.",
     L"Effacer les textures HD créées depuis votre disque et la copie préparée ? « Générer » les recrée. Vos propres fichiers, captures et sauvegardes ne sont pas touchés. Appuyez à nouveau sur le bouton pour confirmer.",
     L"Die aus deiner Disc erstellten HD-Texturen und die vorbereitete Kopie löschen? „Erzeugen“ erstellt sie neu. Eigene Dateien, Screenshots und Spielstände bleiben unberührt. Zum Bestätigen die Taste erneut drücken.",
     L"Eliminare le texture HD create dal tuo disco e la copia preparata? «Genera» le ricrea. I tuoi file, gli screenshot e i salvataggi non vengono toccati. Premi di nuovo il pulsante per confermare."},
    {L"Real time needs nothing here. The textures it makes are kept in textures\\replace\\auto for the next time.",
     L"El tiempo real no necesita nada aquí. Las texturas que crea se guardan en textures\\replace\\auto para la próxima vez.",
     L"O tempo real não precisa de nada aqui. As texturas que ele cria ficam em textures\\replace\\auto para a próxima vez.",
     L"Le temps réel n'a besoin de rien ici. Les textures qu'il crée sont gardées dans textures\\replace\\auto pour la prochaine fois.",
     L"Echtzeit braucht hier nichts. Die erstellten Texturen bleiben für das nächste Mal in textures\\replace\\auto.",
     L"Il tempo reale non richiede nulla qui. Le texture che crea restano in textures\\replace\\auto per la volta successiva."},
    {L"This reads your disc (about a minute), then makes the HD textures: seconds with the built-in filter, longer with Real-ESRGAN. You can stop it and play: it continues where it stopped.",
     L"Esto lee tu disco (cerca de un minuto) y luego crea las texturas HD: segundos con el filtro integrado, más con Real-ESRGAN. Puedes detenerlo y jugar: continúa donde se quedó.",
     L"Isto lê o seu disco (cerca de um minuto) e depois cria as texturas HD: segundos com o filtro integrado, mais com o Real-ESRGAN. Você pode parar e jogar: continua de onde parou.",
     L"Cela lit votre disque (environ une minute), puis crée les textures HD : quelques secondes avec le filtre intégré, plus avec Real-ESRGAN. Vous pouvez l'arrêter et jouer : il reprend où il s'est arrêté.",
     L"Dies liest deine Disc (etwa eine Minute) und erstellt dann die HD-Texturen: Sekunden mit dem eingebauten Filter, länger mit Real-ESRGAN. Du kannst abbrechen und spielen: Es setzt dort fort, wo es aufgehört hat.",
     L"Legge il tuo disco (circa un minuto) e poi crea le texture HD: pochi secondi con il filtro integrato, di più con Real-ESRGAN. Puoi fermarlo e giocare: riprende da dove si era fermato."},
    {L"Stop making HD textures and play? It resumes later. Press Play again to confirm.",
     L"¿Detener la creación de texturas HD y jugar? Continúa después. Pulsa Jugar otra vez para confirmar.",
     L"Parar a criação das texturas HD e jogar? Continua depois. Pressione Jogar de novo para confirmar.",
     L"Arrêter la création des textures HD et jouer ? Elle reprendra plus tard. Appuyez à nouveau sur Jouer pour confirmer.",
     L"Die HD-Texturen-Erstellung stoppen und spielen? Sie wird später fortgesetzt. Zum Bestätigen erneut Spielen drücken.",
     L"Fermare la creazione delle texture HD e giocare? Riprende dopo. Premi di nuovo Gioca per confermare."},
    {L"Stopped to play. The HD textures already made are kept; Generate HD Textures continues where it stopped.",
     L"Detenido para jugar. Las texturas HD ya creadas se conservan; «Generar texturas HD» continúa donde se quedó.",
     L"Parado para jogar. As texturas HD já criadas são mantidas; \"Gerar texturas HD\" continua de onde parou.",
     L"Arrêté pour jouer. Les textures HD déjà créées sont conservées ; « Générer les textures HD » reprend où il s'est arrêté.",
     L"Zum Spielen gestoppt. Bereits erstellte HD-Texturen bleiben erhalten; „HD-Texturen erzeugen“ setzt dort fort, wo es aufgehört hat.",
     L"Fermato per giocare. Le texture HD già create vengono conservate; «Genera texture HD» riprende da dove si era fermato."},
    {L"Cancelled. The textures already made are kept; Generate HD Textures continues where it stopped.",
     L"Cancelado. Las texturas ya creadas se conservan; «Generar texturas HD» continúa donde se quedó.",
     L"Cancelado. As texturas já criadas são mantidas; \"Gerar texturas HD\" continua de onde parou.",
     L"Annulé. Les textures déjà créées sont conservées ; « Générer les textures HD » reprend où il s'est arrêté.",
     L"Abgebrochen. Bereits erstellte Texturen bleiben erhalten; „HD-Texturen erzeugen“ setzt dort fort, wo es aufgehört hat.",
     L"Annullato. Le texture già create vengono conservate; «Genera texture HD» riprende da dove si era fermato."},
    {L"Reading your disc", L"Leyendo tu disco", L"Lendo o seu disco", L"Lecture de votre disque", L"Deine Disc wird gelesen", L"Lettura del tuo disco"},
    {L"Making HD textures", L"Creando texturas HD", L"Criando texturas HD", L"Création des textures HD", L"HD-Texturen werden erstellt", L"Creazione texture HD"},
    {L"Preparing", L"Preparando", L"Preparando", L"Préparation", L"Vorbereitung", L"Preparazione"},
    {L"Reading the textures of the disc failed: {0} (details in extract.log)", L"No se pudieron leer las texturas del disco: {0} (detalles en extract.log)", L"Falha ao ler as texturas do disco: {0} (detalhes em extract.log)", L"Échec de la lecture des textures du disque : {0} (détails dans extract.log)", L"Die Texturen der Disc konnten nicht gelesen werden: {0} (Details in extract.log)", L"Lettura delle texture del disco non riuscita: {0} (dettagli in extract.log)"},
    {L"{0} generated files removed ({1} freed). Generate HD Textures makes them again from your disc.",
     L"{0} archivos generados eliminados ({1} liberados). «Generar texturas HD» los crea de nuevo desde tu disco.",
     L"{0} arquivos gerados removidos ({1} liberados). \"Gerar texturas HD\" os cria de novo a partir do seu disco.",
     L"{0} fichiers générés supprimés ({1} libérés). « Générer les textures HD » les recrée depuis votre disque.",
     L"{0} erzeugte Dateien entfernt ({1} frei). „HD-Texturen erzeugen“ erstellt sie aus deiner Disc neu.",
     L"{0} file generati rimossi ({1} liberati). «Genera texture HD» li ricrea dal tuo disco."},
    {L"Some generated files could not be removed ({0} removed).", L"Algunos archivos generados no se pudieron eliminar ({0} eliminados).", L"Alguns arquivos gerados não puderam ser removidos ({0} removidos).", L"Certains fichiers générés n'ont pas pu être supprimés ({0} supprimés).", L"Einige erzeugte Dateien konnten nicht entfernt werden ({0} entfernt).", L"Alcuni file generati non sono stati rimossi ({0} rimossi)."},
};

std::atomic<int> g_lang{kEnglish};
std::once_flag g_built;
std::unordered_map<std::wstring, const Row*> g_index;

}  // namespace

const wchar_t* LangName(int lang) {
  static const wchar_t* names[kLangCount] = {L"English", L"Español", L"Português (Brasil)", L"Français", L"Deutsch", L"Italiano"};
  return names[std::clamp(lang, 0, kLangCount - 1)];
}

int Detect() {
  switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_SPANISH: return kSpanish;
    case LANG_PORTUGUESE: return kPortuguese;
    case LANG_FRENCH: return kFrench;
    case LANG_GERMAN: return kGerman;
    case LANG_ITALIAN: return kItalian;
    default: return kEnglish;
  }
}

void Set(int lang) { g_lang = std::clamp(lang, 0, kLangCount - 1); }
int Get() { return g_lang; }

const wchar_t* T(const wchar_t* english) {
  const int lang = g_lang;
  if (lang == kEnglish || !english) return english;
  std::call_once(g_built, [] {
    for (const Row& r : kRows) g_index.emplace(r.t[0], &r);
  });
  const auto it = g_index.find(english);
  return it == g_index.end() || !it->second->t[lang] ? english : it->second->t[lang];
}

std::wstring F(const wchar_t* english, std::initializer_list<std::wstring> args) {
  std::wstring s = T(english);
  int i = 0;
  for (const std::wstring& a : args) {
    const std::wstring tag = L"{" + std::to_wstring(i++) + L"}";
    for (std::size_t at; (at = s.find(tag)) != std::wstring::npos;) s.replace(at, tag.size(), a);
  }
  return s;
}

}  // namespace i18n
