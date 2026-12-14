import QtQuick
import QtQuick.Effects
import QtQuick.Shapes
import Quickshell
import Quickshell.Io
import Quickshell.Wayland

ShellRoot {
    id: root

    // ── réglages : tout est dans config.json ─────────────────────────
    readonly property string cheminConfig: Quickshell.shellDir.toString().replace(/^file:\/\//, "") + "/config.json"
    // Lecture synchrone initiale : nécessaire avant la création de la surface.
    // watchChanges + configProc : les modifications de config.json sont
    // appliquées immédiatement, sans attendre la réouverture du panneau.
    FileView {
        id: configInitial
        path: root.cheminConfig
        preload: true
        blockLoading: true
        printErrors: false
        watchChanges: true
        onLoaded: root.appliquerConfig(text())
        onFileChanged: { if (!configProc.running) configProc.running = true }
    }
    property bool blurActif: {
        try { return JSON.parse(configInitial.text()).blur_enabled !== false }
        catch (e) { return true }
    }
    property bool forceCache: false

    // Lecture de config.json au démarrage et à chaque ouverture du panneau (pas de polling).
    property string derniereConfig: ""
    Process {
        id: configProc
        command: ["cat", root.cheminConfig]
        stdout: StdioCollector {
            onStreamFinished: root.appliquerConfig(this.text)
        }
    }

    // ── géométrie du carrousel ──────────────────────────────────────
    // La carte active garde la forme actuelle (parallélogramme arrondi).
    // Les voisines sont des bandes étroites de hauteur pleine, comme dans
    // quickPaper backup : pas de mise à l'échelle, donc pas d'empilement.
    // Valeurs par défaut : config.json fait foi dès qu'il est chargé.
    property int carteL: 535
    property int carteH: 320
    // Pente horizontale de la carte : x' = x - slant * y
    property real slant: 0.30
    property int margeCarte: 80
    // Largeur d'une carte voisine (bande) et espace entre deux cartes.
    property int largeurTranche: 64
    property int espacement: 8
    property int rayonCarte: 12
    property int voisinesVisibles: 8
    // Opacité commune à toutes les bandes voisines (config.json :
    // neighbor_opacity). Pas de dégradé selon la distance.
    property real opaciteVoisine: 0.7
    // Opacité du voile sombre plein écran (config.json : overlay_opacity).
    property real overlayOpacite: 0.9
    // Activation du voile sombre (config.json : overlay_enabled).
    property bool overlayActif: true
    // Hauteur de la rangée : la carte, sa marge, plus la place du nom sous la carte.
    readonly property int hauteurRangee: carteH + margeCarte + 16
    readonly property real cisaille: slant * carteH
    // Largeur de slot du ListView = largeur d'une bande. Les slots ne bougent
    // jamais : c'est la carte qui s'élargit (donc pas de re-layout au scroll).
    readonly property real pas: largeurTranche
    // Décalage qui repousse la bande voisine pour laisser la place à la carte
    // active et conserver exactement `espacement` entre les deux.
    readonly property real ecart: (carteL - largeurTranche) / 2

    // ── second mode : colonne verticale collée à un bord ────────────
    // view_mode = "carousel" (défaut) ou "vertical" (config.json).
    // En mode vertical : barre de recherche en haut, miniatures empilées
    // verticalement sur le bord gauche ou droit, sans pente. La carte du
    // milieu peut être agrandie en hauteur (vertical_active_height).
    property string modeAffichage: "carousel"
    readonly property bool modeVertical: modeAffichage === "vertical"
    property string coteVertical: "left"
    property int largeurVerticale: 440
    property int hauteurActiveVerticale: 248
    property int largeurVoisineVerticale: 300
    property int hauteurVoisineVerticale: 90
    property int espacementV: 8
    property int voisinesVerticales: 8
    property int margeVerticale: 48
    property int hautVerticale: 140
    property int basVerticale: 70
    property int hautRechercheVerticale: 40
    // Hauteur d'un slot voisin : les slots ne bougent pas, la carte active
    // déborde et repousse ses voisines (même principe que le carrousel).
    readonly property real pasVertical: hauteurVoisineVerticale
    readonly property real ecartVertical: Math.max(0, (hauteurActiveVerticale - hauteurVoisineVerticale) / 2)

    property int sautRapide: 3
    readonly property string mono: "JetBrainsMono Nerd Font"
    readonly property string sans: "Noto Sans"

    // ── entrées du lanceur ───────────────────────────────────────────
    property string depart: Quickshell.env("QUICKPAPER_CURRENT") || ""
    property color accent: Quickshell.env("QUICKPAPER_ACCENT") ? Quickshell.env("QUICKPAPER_ACCENT") : "#58d6f7"
    property string ecranNom: Quickshell.env("QUICKPAPER_ECRAN") || ""
    readonly property string dossier: Quickshell.shellDir.toString().replace(/^file:\/\//, "")
    property var tous: []
    property var vue: []
    // Pendant la frappe : aucune animation de liste (le modèle est reconstruit
    // à chaque caractère, les transitions donnaient l'impression d'un rechargement).
    property bool animListe: true
    property bool pret: false; property bool confirme: false
    // Instance résidente : le panneau est masqué/affiché par IPC au lieu de
    // tuer et relancer Quickshell à chaque appui (le boot coûte ~300 ms).
    property bool ouvert: Quickshell.env("QUICKPAPER_HIDDEN") !== "1"
    property bool recentrer: false
    property bool aBouge: false
    // Vrai pendant la résolution de l'écran focalisé : on diffère l'affichage
    // d'un tick pour que la surface naisse sur le bon moniteur.
    property bool enAttenteEcran: false
    property bool applique: false
    property bool vidage: false
    property bool echec: false
    property string enAttente: ""
    property int dureeRemplissage: 1200
    property int dureeVidage: 2000
    property int dureePulsation: 2000
    property int largeurChargement: 350
    property int hauteurChargement: 5
    property int dureeDefilement: 275
    property int dureeOpacite: 160

    Component.onCompleted: {
        try { root.appliquerConfig(configInitial.text()) } catch (e) {}
        if (!ecranProc.running) ecranProc.running = true
        if (root.ouvert) root.appliquerFond()
    }

    // Lecture directe de config.json : les valeurs sont réappliquées au démarrage
    // et à chaque ouverture du panneau.
    function appliquerConfig(texte) {
        let d
        try { d = JSON.parse(texte) } catch (e) { return }
        if (texte === root.derniereConfig) return
        root.derniereConfig = texte
        const n = (v, def) => typeof v === "number" && isFinite(v) ? v : def
        const ancienMode = root.modeVertical
        const ancienIndex = root.pret ? root.indexListe() : -1
        const ancienTexte = root.pret ? root.texteActif() : ""
        carteL = Math.max(1, n(d.card_width, carteL))
        carteH = Math.max(1, n(d.card_height, carteH))
        slant = n(d.slant, slant)
        margeCarte = Math.max(0, n(d.card_margin, margeCarte))
        rayonCarte = Math.max(0, Math.round(n(d.card_radius, rayonCarte)))
        largeurTranche = Math.max(8, n(d.neighbor_width, largeurTranche))
        espacement = Math.max(0, n(d.spacing, espacement))
        opaciteVoisine = Math.max(0, Math.min(1, n(d.neighbor_opacity, opaciteVoisine)))
        overlayOpacite = Math.max(0, Math.min(1, n(d.overlay_opacity, overlayOpacite)))
        overlayActif = typeof d.overlay_enabled === "boolean" ? d.overlay_enabled : overlayActif
        voisinesVisibles = Math.max(0, n(d.visible_neighbors, voisinesVisibles))
        sautRapide = Math.max(1, Math.round(n(d.fast_jump, sautRapide)))

        // Second mode d'affichage (accepte aussi "sidebar"/"verticale").
        const modeBrut = String(d.view_mode || d.mode || modeAffichage).toLowerCase()
        modeAffichage = (modeBrut === "vertical" || modeBrut === "verticale" || modeBrut === "sidebar") ? "vertical" : "carousel"
        coteVertical = String(d.vertical_side || d.side || coteVertical).toLowerCase() === "right" ? "right" : "left"
        largeurVerticale = Math.max(80, n(d.vertical_width, largeurVerticale))
        hauteurActiveVerticale = Math.max(20, n(d.vertical_active_height, hauteurActiveVerticale))
        largeurVoisineVerticale = Math.max(20, n(d.vertical_neighbor_width, largeurVoisineVerticale))
        hauteurVoisineVerticale = Math.max(10, n(d.vertical_neighbor_height, hauteurVoisineVerticale))
        espacementV = Math.max(0, n(d.vertical_spacing, n(d.spacing, espacementV)))
        voisinesVerticales = Math.max(0, n(d.vertical_visible_neighbors, voisinesVerticales))
        margeVerticale = Math.max(0, n(d.vertical_margin, margeVerticale))
        hautVerticale = Math.max(0, n(d.vertical_top, hautVerticale))
        basVerticale = Math.max(0, n(d.vertical_bottom, basVerticale))
        hautRechercheVerticale = Math.max(0, n(d.vertical_search_top, hautRechercheVerticale))
        if (largeurVoisineVerticale > largeurVerticale)
            largeurVoisineVerticale = largeurVerticale
        if (hauteurActiveVerticale < hauteurVoisineVerticale)
            hauteurActiveVerticale = hauteurVoisineVerticale

        if (ancienMode !== root.modeVertical && root.pret)
            root.changerMode(ancienIndex, ancienTexte)
        dureeRemplissage = Math.max(1, n(d.fill_duration, dureeRemplissage))
        dureeVidage = Math.max(1, n(d.unfill_duration, dureeVidage))
        dureePulsation = Math.max(100, n(d.pulse_duration, dureePulsation))
        largeurChargement = n(d.loading_width, largeurChargement)
        hauteurChargement = n(d.loading_height, hauteurChargement)
        dureeDefilement = n(d.scroll_duration, dureeDefilement)
        dureeOpacite = n(d.opacity_duration, dureeOpacite)
        const actif = typeof d.blur_enabled === "boolean" ? d.blur_enabled : true
        if (actif !== blurActif) {
            blurActif = actif
            root.forceCache = true
            Qt.callLater(() => root.forceCache = false)
        }
        if (ouvert) root.appliquerFond()
    }

    // Fond : blur et fenêtres visibles derrière le panneau (config.json).
    Process {
        id: fondOn
        command: ["python3", "-S", root.dossier + "/fond.py", "on"]
    }
    Process {
        id: fondOff
        command: ["python3", "-S", root.dossier + "/fond.py", "off"]
    }
    function appliquerFond() {
        if (root.blurActif && !fondOn.running) fondOn.running = true
    }
    function retirerFond() {
        if (!fondOff.running) fondOff.running = true
    }

    // ── vue active : carrousel ou colonne verticale ─────────────────
    function listeActive() {
        return root.modeVertical ? listeV : listeC
    }
    function barreActive() {
        return root.modeVertical ? rechercheV : rechercheC
    }
    function texteActif() {
        return root.modeVertical ? rechercheV.texte : rechercheC.texte
    }
    function indexListe() {
        if (!root.pret) return -1
        return root.listeActive().currentIndex
    }
    // Bascule de mode sans perdre la sélection ni la recherche en cours.
    function changerMode(idx, texte) {
        const l = root.listeActive()
        const barre = root.barreActive()
        if (texte) barre.definirTexte(texte)
        if (idx >= 0 && idx < images.count) l.currentIndex = idx
        Qt.callLater(() => {
            if (l.currentIndex >= 0) l.positionViewAtIndex(l.currentIndex, ListView.Center)
            if (root.ouvert) root.barreActive().focuser()
        })
    }
    function texteModifie() {
        root.animListe = false
        finAnim.restart()
        rechercher.restart()
    }
    function traiterTouche(e) {
        const k = e.key
        const l = root.listeActive()
        const last = images.count - 1
        const saut = root.sautRapide
        if (k === Qt.Key_Escape) root.annuler()
        else if (k === Qt.Key_Return || k === Qt.Key_Enter) root.valider()
        else {
            if (root.modeVertical) {
                if (k === Qt.Key_Down || k === Qt.Key_Tab) l.incrementCurrentIndex()
                else if (k === Qt.Key_Up || k === Qt.Key_Backtab) l.decrementCurrentIndex()
                else if (k === Qt.Key_PageDown) { if (images.count) l.currentIndex = Math.min(last, l.currentIndex + saut) }
                else if (k === Qt.Key_PageUp) { if (images.count) l.currentIndex = Math.max(0, l.currentIndex - saut) }
                else if (k === Qt.Key_Home) l.currentIndex = 0
                else if (k === Qt.Key_End) l.currentIndex = last
                else return
            } else {
                if (k === Qt.Key_Right || k === Qt.Key_Tab) l.incrementCurrentIndex()
                else if (k === Qt.Key_Left || k === Qt.Key_Backtab) l.decrementCurrentIndex()
                else if (k === Qt.Key_PageDown) { if (images.count) l.currentIndex = Math.min(last, l.currentIndex + saut) }
                else if (k === Qt.Key_PageUp) { if (images.count) l.currentIndex = Math.max(0, l.currentIndex - saut) }
                else if (k === Qt.Key_Home) l.currentIndex = 0
                else if (k === Qt.Key_End) l.currentIndex = last
                else return
            }
            root.aBouge = true
        }
        e.accepted = true
    }
    function cheminCourant() {
        const l = root.listeActive()
        return l.currentIndex >= 0 && l.currentIndex < images.count ? images.get(l.currentIndex).chemin : ""
    }
    function lancer(c) {
        root.applique = true
        root.vidage = false
        root.confirme = false
        root.echec = false
        root.codeSortie = -1
        minFillTimer.restart()
        vidageTimer.stop()
        applyProc.command = [root.dossier + "/theme.sh", c]
        applyProc.running = true
    }
    function valider() {
        const c = cheminCourant()
        if (!c) return
        if (c === depart) {
            root.confirme = true; confirmer.restart()
            return
        }
        depart = c
        root.hoverGele = true
        degelHover.restart()
        if (applyProc.running) root.enAttente = c
        else root.lancer(c)
    }
    // Fermeture : on masque simplement le panneau pour garder l'instance chaude (bascule instantanée).
    function cacher() {
        root.ouvert = false
        root.enAttenteEcran = false
        root.hoverGele = false
        degelHover.stop()
        hoverDebounce.stop()
        root.retirerFond()
    }
    function montrer() {
        root.enAttenteEcran = true
        if (!ecranProc.running) ecranProc.running = true
        root.recentrer = true
        root.aBouge = false
        root.confirme = false
        root.echec = false
        root.hoverGele = false
        degelHover.stop()
        hoverDebounce.stop()
        if (root.texteActif()) {
            root.barreActive().vider()
            rechercher.stop()
            root.remplir(root.tous)
        }
        if (!initProc.running) initProc.running = true
        root.appliquerFond()
    }
    function basculer() { if (root.ouvert) root.cacher(); else root.montrer() }
    function annuler() { root.cacher() }

    IpcHandler {
        target: "quickPaper"
        function toggle(): void { root.basculer() }
        function afficher(): void { root.montrer() }
        function masquer(): void { root.cacher() }
    }

    property bool hoverGele: false
    Timer {
        id: degelHover
        interval: 150
        onTriggered: root.hoverGele = false
    }

    property int codeSortie: -1
    Timer { id: confirmer; interval: 2000; onTriggered: root.confirme = false }
    Timer {
        id: minFillTimer
        interval: root.dureeRemplissage
        onTriggered: if (!applyProc.running && root.applique) root.terminerApplication()
    }
    Timer {
        id: vidageTimer
        interval: root.dureeVidage
        onTriggered: {
            root.vidage = false
            root.echec = false
        }
    }
    function terminerApplication() {
        root.applique = false
        if (root.enAttente) {
            const c = root.enAttente
            root.enAttente = ""
            root.lancer(c)
            return
        }
        if (root.codeSortie === 0) {
            root.echec = false
            root.confirme = true
            root.vidage = true
            confirmer.restart()
            vidageTimer.restart()
            if (!accentProc.running) accentProc.running = true
        } else {
            root.echec = true
            confirmer.restart()
            vidageTimer.restart()
        }
    }
    Timer {
        id: hoverDebounce
        interval: 15
        property int pendingIndex: -1
        onPendingIndexChanged: { if (!root.hoverGele) restart() }
        onTriggered: { if (pendingIndex >= 0 && !root.hoverGele) { root.listeActive().currentIndex = pendingIndex; root.aBouge = true } }
    }

    FileView {
        id: accentWatch
        path: Quickshell.env("HOME") + "/.cache/matugen/quickpaper-accent.conf"
        printErrors: false
        watchChanges: true
        onFileChanged: { if (!accentProc.running) accentProc.running = true }
    }

    Process {
        id: accentProc
        command: ["sh", "-c", "awk '/^active_border_color/{print $2; exit}' ~/.cache/matugen/quickpaper-accent.conf"]
        stdout: StdioCollector {
            onStreamFinished: {
                const c = (this.text || "").trim()
                if (/^#[0-9a-fA-F]{6,8}$/.test(c)) root.accent = c
            }
        }
    }

    Process {
        id: applyProc
        onExited: exitCode => {
            root.codeSortie = exitCode
            if (!minFillTimer.running) root.terminerApplication()
        }
    }

    ListModel { id: images }
    function remplir(entrees) {
        const garde = cheminCourant()
        // NE PAS basculer `pret` ici : cela masquait le PanelWindow à chaque
        // frappe, donc la surface était recréée et mango rejouait le fade
        // d'ouverture de la layer quickPaper.
        images.clear()
        if (entrees.length > 0) images.append(entrees)
        root.vue = entrees
        const i = entrees.findIndex(e => e.chemin === (garde || depart))
        const l = root.listeActive()
        l.currentIndex = i >= 0 ? i : 0
        if (!pret) pret = true
        Qt.callLater(() => {
            const active = root.listeActive()
            if (active.currentIndex >= 0) active.positionViewAtIndex(active.currentIndex, ListView.Center)
        })
    }
    function normaliser(s) {
        return s.toLowerCase().normalize("NFD").replace(/[\u0300-\u036f]/g, "")
    }
    // Score « fzf-like » : on essaie chaque occurrence du 1er caractère et on
    // garde la meilleure (le match glouton ratait « dark red forest » pour « red »).
    // Bonus début de mot / séquence contiguë / départ tôt ; pénalité trou + longueur.
    function scoreFlou(terme, texte) {
        let meilleur = -1
        for (let s = 0; s < texte.length; ++s) {
            if (texte[s] !== terme[0]) continue
            let ti = s, score = 0, suite = 0, dernier = -2, ok = true
            for (let i = 0; i < terme.length; ++i) {
                let trouve = -1
                while (ti < texte.length) {
                    if (texte[ti] === terme[i]) { trouve = ti; ++ti; break }
                    ++ti
                }
                if (trouve < 0) { ok = false; break }
                const debutMot = trouve === 0 || /[\s_\-./]/.test(texte[trouve - 1])
                suite = trouve === dernier + 1 ? suite + 1 : 0
                score += 16
                if (debutMot) score += 14
                score += suite * 10
                if (i === 0) score += Math.max(0, 12 - trouve)
                if (dernier >= 0 && trouve > dernier + 1) score -= (trouve - dernier - 1) * 2
                dernier = trouve
            }
            if (ok && score > meilleur) meilleur = score
        }
        return meilleur < 0 ? -1 : meilleur - texte.length * 0.05
    }
    function filtrer(q) {
        const termes = normaliser(q).split(/\s+/).filter(t => t)
        if (!termes.length) {
            if (!memeListe(root.tous, root.vue)) remplir(root.tous)
            return
        }
        const scores = []
        for (const e of tous) {
            const nom = normaliser(e.nom)
            let total = 0
            for (const t of termes) {
                const s = scoreFlou(t, nom)
                if (s < 0) { total = -1; break }
                total += s
            }
            if (total >= 0) scores.push({ e: e, s: total })
        }
        // Égalité : nom le plus court d'abord (comme fzf), puis ordre stable.
        scores.sort((a, b) => b.s - a.s || a.e.nom.length - b.e.nom.length)
        const res = scores.map(x => x.e)
        // Une frappe qui ne change pas le résultat ne reconstruit pas le modèle.
        if (!memeListe(res, root.vue)) remplir(res)
    }
    function memeListe(a, b) {
        if (a.length !== b.length) return false
        for (let i = 0; i < a.length; ++i)
            if (a[i].chemin !== b[i].chemin) return false
        return true
    }
    Process {
        id: ecranProc
        command: ["mmsg", "get", "cursorpos"]
        stdout: StdioCollector {
            onStreamFinished: {
                try {
                    const m = JSON.parse(this.text).monitor
                    if (m && Quickshell.screens.find(s => s.name === m)) root.ecranNom = m
                } catch (e) {
                    console.warn("quickPaper ecran:", e)
                }
                if (!root.ecranNom && Quickshell.screens.length > 0)
                    root.ecranNom = Quickshell.screens[0].name
                if (root.enAttenteEcran) {
                    root.enAttenteEcran = false
                    root.ouvert = true
                }
            }
        }
    }

    Process {
        id: initProc
        running: true
        command: ["python3", "-S", root.dossier + "/init.py"]
        stdout: StdioCollector {
            onStreamFinished: {
                try {
                    const data = JSON.parse(this.text);
                    if (data.depart) root.depart = data.depart;
                    if (data.accent && !Quickshell.env("QUICKPAPER_ACCENT")) root.accent = data.accent;
                    if (data.entries) {
                        const change = !root.pret || !root.memeListe(root.tous, data.entries);
                        root.tous = data.entries;
                        if (change) {
                            const q = root.texteActif();
                            if (q.trim()) root.filtrer(q);
                            else root.remplir(root.tous);
                        } else if (root.recentrer && !root.aBouge) {
                            const i = root.tous.findIndex(e => e.chemin === root.depart);
                            if (i >= 0) root.listeActive().currentIndex = i;
                        }
                        root.recentrer = false;
                    }
                } catch (e) {
                    console.warn("quickPaper init failed:", e);
                }
            }
        }
    }
    // 120 ms : laisse le temps à une frappe rapide de se terminer avant de
    // filtrer (25 ms relançait le filtre à chaque caractère).
    Timer { id: rechercher; interval: 120; onTriggered: root.filtrer(root.texteActif()) }
    Timer { id: finAnim; interval: 200; onTriggered: root.animListe = true }

    // Barre de recherche commune aux deux modes. `texte` suit la saisie,
    // `modifie`/`touche` sont relayés au ShellRoot (filtre et clavier).
    component BarreRecherche: Rectangle {
        id: barre
        property string texte: champ.text
        property string compte: ""
        signal modifie(string value)
        signal touche(var evenement)
        function focuser() { champ.forceActiveFocus() }
        function vider() { champ.text = "" }
        function definirTexte(t) { if (champ.text !== t) champ.text = t }
        height: 40
        radius: 12
        color: "#e6000000"
        border.color: champ.text ? root.accent : "#40ffffff"
        border.width: 1.5

        Text {
            id: loupe
            anchors.verticalCenter: parent.verticalCenter
            x: 14; text: "󰍉"; color: root.accent
            font.family: root.mono; font.pixelSize: 18
        }
        TextInput {
            id: champ
            anchors { left: loupe.right; leftMargin: 10; right: compteAff.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
            color: "white"; font.family: root.sans; font.pixelSize: 15
            selectionColor: root.accent
            clip: true
            onTextChanged: barre.modifie(text)
            Text { visible: !champ.text; text: "Rechercher …"; color: "#80ffffff"; font: champ.font }
            Keys.onPressed: e => barre.touche(e)
        }
        Text {
            id: compteAff
            anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
            text: barre.compte
            color: "#99ffffff"; font.family: root.mono; font.pixelSize: 12
        }
    }

    PanelWindow {
        id: panneau
        anchors { top: true; bottom: true; left: true; right: true }
        screen: (root.ecranNom ? Quickshell.screens.find(s => s.name === root.ecranNom) : null) ?? Quickshell.screens[0]
        visible: root.pret && root.ouvert && root.ecranNom !== "" && !root.forceCache
        color: "transparent"
        exclusionMode: ExclusionMode.Ignore
        WlrLayershell.layer: WlrLayer.Overlay
        WlrLayershell.namespace: root.blurActif ? "quickPaper" : "quickPaper-noblur"
        WlrLayershell.keyboardFocus: root.ouvert ? WlrKeyboardFocus.Exclusive : WlrKeyboardFocus.None
        onVisibleChanged: if (visible) {
            root.barreActive().focuser()
            const l = root.listeActive()
            if (l.currentIndex >= 0) Qt.callLater(() => l.positionViewAtIndex(l.currentIndex, ListView.Center))
        }

        Rectangle {
            anchors.fill: parent
            color: root.overlayActif ? Qt.rgba(0, 0, 0, root.overlayOpacite) : "transparent"
            MouseArea { anchors.fill: parent; onClicked: root.cacher() }
        }

        Column {
            id: scene
            visible: !root.modeVertical
            anchors.centerIn: parent
            width: parent.width
            spacing: 0

            Item {
                width: scene.width
                height: root.hauteurRangee

                ListView {
                    id: listeC
                    anchors.fill: parent
                    orientation: ListView.Horizontal
                    model: images
                    spacing: root.espacement
                    clip: false
                    keyNavigationWraps: false
                    cacheBuffer: Math.max(150, root.voisinesVisibles * root.pas)
                    highlightRangeMode: ListView.StrictlyEnforceRange
                    preferredHighlightBegin: width / 2 - root.pas / 2
                    preferredHighlightEnd: width / 2 + root.pas / 2
                    highlightMoveDuration: root.animListe ? root.dureeDefilement : 0
                    reuseItems: true
                    // animation de slide : les cartes glissent quand on passe de l'une à l'autre
                    // Durée nulle pendant la frappe : le modèle est reconstruit à
                    // chaque filtre, les glissements faisaient « recharger » la liste.
                    displaced: Transition { NumberAnimation { properties: "x"; duration: root.animListe ? root.dureeDefilement : 0; easing.type: Easing.OutCubic } }
                    moveDisplaced: Transition { NumberAnimation { properties: "x"; duration: root.animListe ? root.dureeDefilement : 0; easing.type: Easing.OutCubic } }

                    WheelHandler {
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: e => {
                            const d = e.angleDelta.y !== 0 ? e.angleDelta.y : e.angleDelta.x
                            if (d < 0) listeC.incrementCurrentIndex(); else if (d > 0) listeC.decrementCurrentIndex()
                            if (d !== 0) root.aBouge = true
                        }
                    }

                    delegate: Item {
                        id: slot
                        required property int index
                        required property string chemin
                        required property string mini
                        required property string nom
                        readonly property bool actif: ListView.isCurrentItem
                        readonly property int rang: index - listeC.currentIndex
                        // Contenu : carte pleine pour l'actif, bande étroite sinon.
                        readonly property real largeur: slot.actif ? root.carteL : root.largeurTranche
                        // Boîte du parallélogramme : largeur + cisaillement.
                        readonly property real boite: slot.largeur + root.cisaille
                        readonly property bool dansLaVue: Math.abs(slot.rang) <= root.voisinesVisibles
                        width: root.pas
                        height: listeC.height
                        z: slot.actif ? 100 : 50

                        Item {
                            id: visuel
                            width: slot.boite
                            height: root.carteH
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.horizontalCenter: parent.horizontalCenter
                            readonly property real ox: (imageCarte.width - width) / 2
                            readonly property real rayonEffectif: Math.min(root.rayonCarte, Math.min(Math.max(0, width - root.cisaille), height) / 2)
                            readonly property real slantHypot: Math.hypot(root.cisaille, height) || 1
                            readonly property real sx: rayonEffectif * root.cisaille / slantHypot
                            readonly property real sy: rayonEffectif * height / slantHypot
                            // L'actif reste centré dans son slot ; les bandes sont
                            // repoussées de `ecart` pour laisser la place à la carte
                            // élargie et garder exactement `espacement` entre elles.
                            // Translate (et non un x calculé) : la largeur et la
                            // poussée s'animent alors indépendamment, sans à-coups.
                            transform: Translate {
                                x: slot.actif ? 0 : (slot.rang > 0 ? root.ecart : -root.ecart)
                                Behavior on x { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                            }
                            opacity: slot.dansLaVue ? (slot.actif ? 1 : root.opaciteVoisine) : 0
                            visible: opacity > 0
                            Behavior on width { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                            Behavior on opacity { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeOpacite; easing.type: Easing.OutCubic } }

                            // Géométrie partagée du parallélogramme arrondi (masque + bordure).
                            component ParallelogramPath: ShapePath {
                                startX: visuel.ox + root.cisaille - visuel.sx
                                startY: visuel.sy
                                PathQuad {
                                    x: visuel.ox + root.cisaille + visuel.rayonEffectif
                                    y: 0
                                    controlX: visuel.ox + root.cisaille
                                    controlY: 0
                                }
                                PathLine {
                                    x: visuel.ox + visuel.width - visuel.rayonEffectif
                                    y: 0
                                }
                                PathQuad {
                                    x: visuel.ox + visuel.width - visuel.sx
                                    y: visuel.sy
                                    controlX: visuel.ox + visuel.width
                                    controlY: 0
                                }
                                PathLine {
                                    x: visuel.ox + visuel.width - root.cisaille + visuel.sx
                                    y: visuel.height - visuel.sy
                                }
                                PathQuad {
                                    x: visuel.ox + visuel.width - root.cisaille - visuel.rayonEffectif
                                    y: visuel.height
                                    controlX: visuel.ox + visuel.width - root.cisaille
                                    controlY: visuel.height
                                }
                                PathLine {
                                    x: visuel.ox + visuel.rayonEffectif
                                    y: visuel.height
                                }
                                PathQuad {
                                    x: visuel.ox + visuel.sx
                                    y: visuel.height - visuel.sy
                                    controlX: visuel.ox
                                    controlY: visuel.height
                                }
                                PathLine {
                                    x: visuel.ox + root.cisaille - visuel.sx
                                    y: visuel.sy
                                }
                            }

                            // Image de taille fixe : pas de recalcul de crop ni de
                            // réallocation de texture FBO pendant l'animation de largeur.
                            Image {
                                id: imageCarte
                                width: root.carteL + root.cisaille
                                height: root.carteH
                                anchors.centerIn: parent
                                source: slot.mini ? ("file://" + slot.mini) : ""
                                sourceSize: Qt.size(720, 405)
                                fillMode: Image.PreserveAspectCrop
                                asynchronous: true
                                cache: true
                                smooth: true
                                visible: false
                            }

                            Item {
                                id: masqueCarte
                                anchors.fill: imageCarte
                                layer.enabled: true
                                visible: false

                                Shape {
                                    anchors.fill: parent
                                    preferredRendererType: Shape.CurveRenderer
                                    ParallelogramPath {
                                        fillColor: "white"
                                        strokeColor: "transparent"
                                        strokeWidth: -1
                                    }
                                }
                            }

                            MultiEffect {
                                source: imageCarte
                                anchors.fill: imageCarte
                                maskEnabled: true
                                maskSource: masqueCarte
                            }

                            // Bordure de 3 px sur la carte centrée (fondu doux).
                            Shape {
                                id: bordureCarte
                                anchors.fill: imageCarte
                                preferredRendererType: Shape.CurveRenderer
                                opacity: slot.actif ? 1 : 0
                                visible: opacity > 0
                                Behavior on opacity { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                                ParallelogramPath {
                                    fillColor: "transparent"
                                    strokeColor: Qt.rgba(1, 1, 1, 0.99)
                                    strokeWidth: 3
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                hoverEnabled: !root.hoverGele
                                cursorShape: Qt.PointingHandCursor
                                onEntered: if (!root.hoverGele) hoverDebounce.pendingIndex = slot.index
                                onClicked: { root.aBouge = true; listeC.currentIndex = slot.index; root.valider() }
                            }
                        }
                    }
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    // Le nom passe SOUS la carte (avant, ancré en bas de la rangée,
                    // il débordait sur le bas de la carte).
                    y: (parent.height + root.carteH) / 2 + 10
                    text: listeC.currentIndex >= 0 && listeC.currentIndex < images.count ? images.get(listeC.currentIndex).nom : ""
                    color: "white"
                    opacity: 0.88
                    font.family: root.sans
                    font.pixelSize: 17
                    font.weight: Font.Normal
                    style: Text.Raised
                    styleColor: "#99000000"
                }
            }

            Item { width: scene.width; height: 24 }

            Item {
                width: scene.width
                height: legende.height
                Column {
                    id: legende
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 10

                    Text {
                        width: scene.width
                        horizontalAlignment: Text.AlignHCenter
                        text: root.applique ? "Applying ..."
                            : root.echec ? "failed"
                            : root.vidage ? "Done 󰄬"
                            : ""
                        opacity: text ? 0.85 : 0
                        color: root.echec ? "#ff6b6b" : root.accent
                        font.family: root.mono
                        font.pixelSize: 12
                        Behavior on opacity { NumberAnimation { duration: 150 } }
                        Behavior on color { ColorAnimation { duration: 250 } }
                    }

                    Rectangle {
                        id: onglet
                        anchors.horizontalCenter: parent.horizontalCenter
                        opacity: (root.applique || root.vidage) ? 1 : 0
                        width: root.largeurChargement; height: root.hauteurChargement; radius: height / 2
                        color: Qt.rgba(root.accent.r, root.accent.g, root.accent.b, 0.25)
                        Rectangle {
                            id: ongletRempli
                            readonly property bool chargementActif: root.applique
                            width: 0
                            height: parent.height; radius: parent.radius
                            color: root.echec ? "#ff6b6b" : root.accent
                            Behavior on color { ColorAnimation { duration: 250 } }
                            states: [
                                State {
                                    name: "rempli"
                                    when: ongletRempli.chargementActif
                                    PropertyChanges { target: ongletRempli; width: onglet.width }
                                },
                                State {
                                    name: "vide"
                                    when: !ongletRempli.chargementActif
                                    PropertyChanges { target: ongletRempli; width: 0 }
                                }
                            ]
                            transitions: [
                                Transition {
                                    to: "rempli"
                                    NumberAnimation { properties: "width"; duration: root.dureeRemplissage; easing.type: Easing.OutCubic }
                                },
                                Transition {
                                    to: "vide"
                                    NumberAnimation { properties: "width"; duration: root.dureeVidage; easing.type: Easing.OutCubic }
                                }
                            ]
                            SequentialAnimation on opacity {
                                id: pulsation
                                running: ongletRempli.chargementActif || root.vidage
                                loops: Animation.Infinite
                                NumberAnimation { from: 1; to: 0.15; duration: root.dureePulsation / 2; easing.type: Easing.InOutSine }
                                NumberAnimation { from: 0.15; to: 1; duration: root.dureePulsation / 2; easing.type: Easing.InOutSine }
                                onStopped: ongletRempli.opacity = 1
                            }
                        }
                    }
                }
            }

            Item { width: scene.width; height: 10 }

            Item {
                width: scene.width
                height: 40
                BarreRecherche {
                    id: rechercheC
                    width: 360
                    anchors.centerIn: parent
                    compte: images.count ? (listeC.currentIndex + 1) + " / " + images.count : "aucun"
                    onModifie: root.texteModifie()
                    onTouche: e => root.traiterTouche(e)
                }
            }

            Item { width: scene.width; height: 12 }

            Item {
                width: scene.width
                height: aide.implicitHeight
                Text {
                    id: aide
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.echec ? "échec — Échap pour masquer"
                        : root.confirme ? "✓  appliqué  —  Échap pour masquer"
                        : "← →   parcourir      ⇞ ⇟  lots      ⏎  appliquer      Échap  Masquer"
                    color: root.echec ? "#ff6b6b" : root.confirme ? root.accent : "#88ffffff"
                    font.family: root.mono; font.pixelSize: 12
                    Behavior on color { ColorAnimation { duration: 200 } }
                }
            }
        }

        // ── mode vertical : colonne collée à gauche ou à droite ─────
        // Recherche en haut, miniatures empilées sans pente. La carte du
        // milieu est agrandie (hauteur configurable) et repousse ses voisines.
        Item {
            id: sceneVerticale
            anchors.fill: parent
            visible: root.modeVertical

            BarreRecherche {
                id: rechercheV
                width: Math.min(360, listeV.width)
                anchors.horizontalCenter: listeV.horizontalCenter
                y: root.hautRechercheVerticale
                compte: images.count ? (listeV.currentIndex + 1) + " / " + images.count : "aucun"
                onModifie: root.texteModifie()
                onTouche: e => root.traiterTouche(e)
            }

            ListView {
                id: listeV
                x: root.coteVertical === "right" ? parent.width - width - root.margeVerticale : root.margeVerticale
                y: root.hautVerticale
                width: root.largeurVerticale
                height: Math.max(1, parent.height - root.hautVerticale - root.basVerticale)
                orientation: ListView.Vertical
                model: images
                spacing: root.espacementV
                // Contrairement au carrousel, la colonne ne doit pas déborder
                // sur la barre de recherche ni sur l'aide en bas.
                clip: true
                keyNavigationWraps: false
                cacheBuffer: Math.max(150, root.voisinesVerticales * (root.pasVertical + root.espacementV))
                highlightRangeMode: ListView.StrictlyEnforceRange
                preferredHighlightBegin: height / 2 - root.pasVertical / 2
                preferredHighlightEnd: height / 2 + root.pasVertical / 2
                highlightMoveDuration: root.animListe ? root.dureeDefilement : 0
                reuseItems: true
                displaced: Transition { NumberAnimation { properties: "y"; duration: root.animListe ? root.dureeDefilement : 0; easing.type: Easing.OutCubic } }
                moveDisplaced: Transition { NumberAnimation { properties: "y"; duration: root.animListe ? root.dureeDefilement : 0; easing.type: Easing.OutCubic } }

                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: e => {
                        const d = e.angleDelta.y !== 0 ? e.angleDelta.y : e.angleDelta.x
                        if (d < 0) listeV.incrementCurrentIndex(); else if (d > 0) listeV.decrementCurrentIndex()
                        if (d !== 0) root.aBouge = true
                    }
                }

                delegate: Item {
                    id: slotV
                    required property int index
                    required property string chemin
                    required property string mini
                    required property string nom
                    readonly property bool actif: ListView.isCurrentItem
                    readonly property int rang: index - listeV.currentIndex
                    readonly property bool dansLaVue: Math.abs(slotV.rang) <= root.voisinesVerticales
                    width: listeV.width
                    height: root.pasVertical
                    z: slotV.actif ? 100 : 50

                    Item {
                        id: visuelV
                        readonly property real largeur: slotV.actif ? root.largeurVerticale : root.largeurVoisineVerticale
                        readonly property real hauteur: slotV.actif ? root.hauteurActiveVerticale : root.hauteurVoisineVerticale
                        readonly property real rayonEffectif: Math.min(root.rayonCarte, Math.min(width, height) / 2)
                        width: largeur
                        height: hauteur
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.verticalCenter: parent.verticalCenter
                        opacity: slotV.dansLaVue ? (slotV.actif ? 1 : root.opaciteVoisine) : 0
                        visible: opacity > 0
                        // Même principe que le carrousel : les voisines sont
                        // repoussées de la moitié de la différence de hauteur.
                        transform: Translate {
                            y: slotV.actif ? 0 : (slotV.rang > 0 ? root.ecartVertical : -root.ecartVertical)
                            Behavior on y { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                        }
                        Behavior on width { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                        Behavior on height { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                        Behavior on opacity { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeOpacite; easing.type: Easing.OutCubic } }

                        // Image fixe (taille max) : le masque s'anime, pas la texture.
                        Image {
                            id: imageCarteV
                            width: root.largeurVerticale
                            height: root.hauteurActiveVerticale
                            anchors.centerIn: parent
                            source: slotV.mini ? ("file://" + slotV.mini) : ""
                            sourceSize: Qt.size(720, 405)
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            cache: true
                            smooth: true
                            visible: false
                        }

                        Item {
                            id: masqueCarteV
                            anchors.fill: imageCarteV
                            layer.enabled: true
                            visible: false

                            Rectangle {
                                anchors.centerIn: parent
                                width: visuelV.width
                                height: visuelV.height
                                radius: visuelV.rayonEffectif
                                color: "white"
                            }
                        }

                        MultiEffect {
                            source: imageCarteV
                            anchors.fill: imageCarteV
                            maskEnabled: true
                            maskSource: masqueCarteV
                        }

                        Rectangle {
                            anchors.fill: parent
                            radius: visuelV.rayonEffectif
                            color: "transparent"
                            border.color: Qt.rgba(1, 1, 1, 0.99)
                            border.width: 3
                            opacity: slotV.actif ? 1 : 0
                            visible: opacity > 0
                            Behavior on opacity { enabled: root.pret && root.animListe; NumberAnimation { duration: root.dureeDefilement; easing.type: Easing.OutCubic } }
                        }

                        MouseArea {
                            anchors.fill: parent
                            hoverEnabled: !root.hoverGele
                            cursorShape: Qt.PointingHandCursor
                            onEntered: if (!root.hoverGele) hoverDebounce.pendingIndex = slotV.index
                            onClicked: { root.aBouge = true; listeV.currentIndex = slotV.index; root.valider() }
                        }
                    }
                }
            }

            // Nom du fond actif, affiché à l'intérieur de l'écran (à droite
            // de la colonne si elle est à gauche, à gauche sinon).
            Text {
                id: titreV
                readonly property int idx: listeV.currentIndex
                readonly property bool aDroite: root.coteVertical === "right"
                text: idx >= 0 && idx < images.count ? images.get(idx).nom : ""
                color: "white"
                opacity: 0.9
                font.family: root.sans
                font.pixelSize: 30
                font.weight: Font.Medium
                style: Text.Raised
                styleColor: "#99000000"
                wrapMode: Text.Wrap
                horizontalAlignment: aDroite ? Text.AlignRight : Text.AlignLeft
                x: aDroite ? root.margeVerticale : listeV.x + listeV.width + 32
                width: Math.max(0, aDroite ? listeV.x - root.margeVerticale - 32 : parent.width - x - root.margeVerticale)
                y: listeV.y + listeV.height / 2 - height / 2
            }

            // État de l'application (même rendu que le carrousel).
            Column {
                id: legendeV
                anchors.horizontalCenter: listeV.horizontalCenter
                y: root.hautRechercheVerticale + 52
                spacing: 10

                Text {
                    width: Math.min(360, listeV.width)
                    horizontalAlignment: Text.AlignHCenter
                    text: root.applique ? "Applying ..."
                        : root.echec ? "failed"
                        : root.vidage ? "Done 󰄬"
                        : ""
                    opacity: text ? 0.85 : 0
                    color: root.echec ? "#ff6b6b" : root.accent
                    font.family: root.mono
                    font.pixelSize: 12
                    Behavior on opacity { NumberAnimation { duration: 150 } }
                    Behavior on color { ColorAnimation { duration: 250 } }
                }

                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    opacity: (root.applique || root.vidage) ? 1 : 0
                    width: root.largeurChargement; height: root.hauteurChargement; radius: height / 2
                    color: Qt.rgba(root.accent.r, root.accent.g, root.accent.b, 0.25)
                    Rectangle {
                        id: ongletRempliV
                        readonly property bool chargementActif: root.applique
                        width: 0
                        height: parent.height; radius: parent.radius
                        color: root.echec ? "#ff6b6b" : root.accent
                        Behavior on color { ColorAnimation { duration: 250 } }
                        states: [
                            State {
                                name: "rempli"
                                when: ongletRempliV.chargementActif
                                PropertyChanges { target: ongletRempliV; width: parent.width }
                            },
                            State {
                                name: "vide"
                                when: !ongletRempliV.chargementActif
                                PropertyChanges { target: ongletRempliV; width: 0 }
                            }
                        ]
                        transitions: [
                            Transition {
                                to: "rempli"
                                NumberAnimation { properties: "width"; duration: root.dureeRemplissage; easing.type: Easing.OutCubic }
                            },
                            Transition {
                                to: "vide"
                                NumberAnimation { properties: "width"; duration: root.dureeVidage; easing.type: Easing.OutCubic }
                            }
                        ]
                        SequentialAnimation on opacity {
                            running: ongletRempliV.chargementActif || root.vidage
                            loops: Animation.Infinite
                            NumberAnimation { from: 1; to: 0.15; duration: root.dureePulsation / 2; easing.type: Easing.InOutSine }
                            NumberAnimation { from: 0.15; to: 1; duration: root.dureePulsation / 2; easing.type: Easing.InOutSine }
                            onStopped: ongletRempliV.opacity = 1
                        }
                    }
                }
            }

            Item {
                x: listeV.x
                width: listeV.width
                height: aideV.implicitHeight
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 24
                Text {
                    id: aideV
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: root.echec ? "échec — Échap pour masquer"
                        : root.confirme ? "✓  appliqué  —  Échap pour masquer"
                        : "↑ ↓ parcourir   ⇞ ⇟ lots   ⏎ appliquer   Échap masquer"
                    color: root.echec ? "#ff6b6b" : root.confirme ? root.accent : "#88ffffff"
                    font.family: root.mono; font.pixelSize: 12
                    Behavior on color { ColorAnimation { duration: 200 } }
                }
            }
        }
    }
}
