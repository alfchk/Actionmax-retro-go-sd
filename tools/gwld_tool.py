"""
gwld_tool.py : outil de preparation des videos et des paquets Singe (.gwld / .gwli / .gwlp) pour Game & Watch (retro-go SD).

Dans les exemples, <SD> est la lettre de la carte SD sur le PC (par exemple E:).

1) CONVERSION DES VIDEOS (par defaut) - a lancer dans le dossier qui contient les jeux :
       python gwld_tool.py
   - trouve tous les framefiles (.txt) qui pointent vers des videos existantes,
     y compris les jeux qui ne sont pas dans la liste connue
   - jeux connus : titre de la liste ; jeux inconnus : le nom du framefile
     est garde tel quel (titre et identifiant)
   - ecrit dans gwld_output/ : Titre.gwld (video), Titre.txt (identifiant)
     et Titre.gwli (index exact des clips)
   - si le .gwld existe deja mais pas son .gwli, il cree juste l'index
   - accepte les numeros d'image negatifs (ex. Thayer's Quest : -16)
   - videos SANS framefile mais avec un .vbi du meme nom (CHD de MAME,
     ex. cubeqst.m2v + cubeqst.vbi) : index exact lu dans le .vbi
   - videos sans framefile ni .vbi : propose (oui/non) de chercher un
     framefile ailleurs par nom de video (--search <dossier> en plus),
     sinon suppose l'image disque 0 au debut (pas fiable)
   - a la fin : compte rendu en anglais + gwld_output/gwld_tool.log
       python gwld_tool.py --list   : catalogue de tous les jeux laserdisc connus

2) PAQUET SINGE (.gwlp) - un fichier par jeu Singe, a poser a cote du .gwld (meme nom) :
       python gwld_tool.py --singe <dossier>\\00-singe2\\Tron --title "Tron"
   Prend le dossier du jeu + le dossier Framework voisin (depot hypseus_singe_data),
   et cree gwld_output/<titre>.gwlp : scripts, images (mode "Minimal"),
   polices, sons (ADPCM), fichiers de config, + l'index .gwli s'il existe deja
   dans gwld_output/ ou a cote du .gwld (--gwld <fichier.gwld>).
   Le titre doit etre le nom du .gwld (sans l'extension).
   Options : --script <fichier.singe> (ex. Triad_HD.singe pour Triad Stone)
   AUTOMATIQUE : si un dossier "singe_data" (copie du depot GitHub
   DirtBagXon/hypseus_singe_data, ~200 jeux, zips de 00-zip-roms decompresses
   au 1er usage dans singe_data/_unzipped) est a cote de l'outil, la conversion
   (1) fabrique toute seule le .gwlp de chaque jeu Singe reconnu (identifiant,
   nom du framefile ou noms des videos). Jeux deja convertis :
       python gwld_tool.py --singe-auto <SD>\\roms\\laserdisc   [--force]
   -> .gwlp manquants dans gwld_output/ (a copier a cote des .gwld).
   Les deux completent aussi la video : les clips en plus que cite le framefile du
   script (ex. spacepirates-extra.m2v des paquets MP, ecran d'accueil) sont pris dans
   singe_data et ajoutes a la conversion, ou a la fin d'un .gwld deja fait (+ .gwli).

3) CADENCE - pour des .gwld deja faits dont on n'a plus les videos :
       python gwld_tool.py --cadence <SD>\\roms\\laserdisc
   Devine 23,976 / 29,97 i/s dans les images et ecrit les .gwli manquants.
   Limite : suppose un seul clip par jeu, et ne distingue pas 25 de 29,97 i/s.
   --force : reecrit les .gwli existants

4) UNE VIDEO, PLUSIEURS JEUX - ex. Space Ace '91 sur la video de Space Ace :
       python gwld_tool.py --link "<SD>\\roms\\laserdisc\\Space Ace '91.gwld" "Space Ace.gwld" ace91
   cree un petit .gwld (quelques octets) qui renvoie vers la video + son .txt

5) JAQUETTES - une image par jeu pour le menu de la console :
       python gwld_tool.py --covers <SD>\\roms\\laserdisc
   prend les images .png / .jpg posees a cote des .gwld (meme nom que le jeu, ou
   l'identifiant : lair.png) et ecrit <SD>\\covers\\laserdisc\\<jeu>.img (JPEG 186x100 max)

6) REPARER DES VIDEOS DEJA CONVERTIES (sans la source) :
       python gwld_tool.py --fix <SD>\\roms\\laserdisc      (ou un seul fichier .gwld)
   recompresse en 320x240 4:2:0 les images que la console refuse (ecran bleu),
   garde le son et l'ordre des images. Aussi propose a la fin d'une conversion.

7b) VOIX D'UNE AUTRE LANGUE (doublages francais, quebecois... : un dossier de .ogg par jeu,
   au nom des clips de la version CD-ROM : a_intro.ogg, b_astart.ogg ...) :
       python gwld_tool.py --voices <dossier des voix> <SD>\\roms\\laserdisc
   -> gwld_output\\<Titre> (FR).gwld (+ .gwli .gwlp .txt) : meme video, son remplace clip par clip
   (langue d'apres le nom du dossier : francais -> FR, canadien/quebec -> FR-CA). Les clips qu'on
   ne sait pas placer surement gardent le son d'origine (liste a l'ecran).

7) EXTRAIRE UN MORCEAU D'UN .gwld EN .mp4 (pour le regarder sur PC) :
       python gwld_tool.py --extract "<SD>\\roms\\laserdisc\\Road Blaster.gwld" 300 60
   (a partir de 300 s, pendant 60 s ; par defaut : les 2 premieres minutes)
   ecrit gwld_output\\<nom>_extrait_<debut>s.mp4

Depend de : Python 3, ffmpeg et ffprobe dans le PATH (conversion).
Optionnel : Pillow et fontTools (pip install pillow fonttools) ; luabc.py et luac_gw.exe
a cote de ce fichier pour les paquets Singe.
"""
import hashlib, lzma, os, re, shutil, struct, subprocess, sys, zlib
if os.path.dirname(os.path.abspath(__file__)) not in sys.path:      # luabc.py est a cote de l outil
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

OUT_DIR = "gwld_output"
OUT_FPS = 24
SR = 22050
SMP = 919
VIDEO_EXT = (".m2v", ".mpg", ".mpeg", ".mp4", ".mkv", ".ogv", ".avi", ".m4v", ".mov")
TMP_DIR = os.path.join(OUT_DIR, "_temp")      # fichiers de travail, supprimes a la fin
T_FRAMES = os.path.join(TMP_DIR, "frames")
T_CLIP = os.path.join(TMP_DIR, "clip")
T_AUDIO = os.path.join(TMP_DIR, "audio.raw")
SKIP_DIRS = (OUT_DIR, "temp_frames", "temp_clip", "_scripts")

# identifiant -> (identifiant ecrit dans le .txt, titre)
KNOWN = {
    # --- jeux a ROM (Daphne / Hypseus) ---
    "ace": ("ace", "Space Ace"), "ace91": ("ace91", "Space Ace 91"), "sae": ("sae", "Space Ace (Enhancement)"),
    "astron": ("astron", "Astron Belt"), "badlands": ("badlands", "Badlands"), "bega": ("bega", "Begas Battle"),
    "blazer": ("blazer", "Star Blazer"), "cliff": ("cliff", "Cliff Hanger"),
    "cobra": ("cobra", "Cobra Command"), "cobraab": ("cobraab", "Cobra Command"),
    "dle11": ("dle11", "Dragons Lair (Enhancement v1.1)"), "dle20": ("dle20", "Dragons Lair (Enhancement v2.0)"),
    "dle21": ("dle21", "Dragons Lair (Enhancement v2.1)"), "esh": ("esh", "Eshs Aurunmilla"),
    "firefox": ("firefox", "Firefox"), "galaxy": ("galaxy", "Galaxy Ranger"), "galaxyr": ("galaxy", "Galaxy Ranger"),
    "gpworld": ("gpworld", "GP World"), "inter": ("interstellar", "Interstellar"),
    "interstellar": ("interstellar", "Interstellar"), "lair": ("lair", "Dragons Lair"),
    "lair2": ("lair2", "Dragons Lair II - Time Warp"), "mach3": ("mach3", "M.A.C.H. 3"),
    "rb": ("roadblaster", "Road Blaster"), "roadblaster": ("roadblaster", "Road Blaster"),
    "cubeqst": ("cubeqst", "Cube Quest"), "cubequest": ("cubeqst", "Cube Quest"),
    "sdq": ("sdq", "Super Don Quix-ote"), "tq": ("tq", "Thayers Quest"), "uvt": ("uvt", "Us vs. Them"),
    # --- jeux Singe ---
    "cops": ("cops", "Cops"), "crimepatrol": ("crimepatrol", "Crime Patrol"), "fastdraw": ("fastdraw", "Fast Draw Showdown"),
    "freedomfighter": ("freedomfighter", "Freedom Fighter"), "gallagher": ("gallagher", "Gallaghers Gallery"),
    "hayate": ("hayate", "Ninja Hayate"), "nhayate": ("hayate", "Ninja Hayate"),
    "johnnyrock": ("johnnyrock", "Who Shot Johnny Rock"), "maddog": ("maddog", "Mad Dog McCree"),
    "maddog2": ("maddog2", "Mad Dog II The Lost Gold"), "marbvice": ("marbvice", "Marbella Vice"),
    "platoon": ("platoon", "Platoon"), "spacepirates": ("spacepirates", "Space Pirates"),
    "tierras": ("tierras", "Tierras Salvajes"), "timegal": ("timegal", "Time Gal"),
    "timetraveler": ("timetraveler", "Time Traveler"),
    "chantze": ("chantze", "Chantzes Stone"), "chantze_hd": ("chantze", "Chantzes Stone"),
    "chantzehd": ("chantze", "Chantzes Stone"),
    # --- autres jeux (pas encore de dumps : prevus pour plus tard) ---
    "gtg": ("gtg", "Goal to Go"), "goaltogo": ("gtg", "Goal to Go"),
    "zorton": ("zorton", "Zorton Brothers"), "zortonbrothers": ("zorton", "Zorton Brothers"),
    "zortonbros": ("zorton", "Zorton Brothers"),
    "quarterh": ("quarterh", "Quarter Horse"), "quarterhorse": ("quarterh", "Quarter Horse"),
    "starrider": ("starrider", "Star Rider"), "starridr": ("starrider", "Star Rider"),
    "nflfoot": ("nflfoot", "NFL Football"), "nflfootball": ("nflfoot", "NFL Football"),
    "casinostrip": ("casinostrip", "Casino Strip"), "cstrip": ("casinostrip", "Casino Strip"),
    "streetviper": ("streetviper", "Street Viper"), "sviper": ("streetviper", "Street Viper"),
    "gal3": ("gal3", "Project Dragoon"), "projectdragoon": ("gal3", "Project Dragoon"),
    "dragoon": ("gal3", "Project Dragoon"),
    "zolgear": ("zolgear", "Attack of the Zolgear"), "attackofthezolgear": ("zolgear", "Attack of the Zolgear"),
    # --- ActionMax : core separe (actionmax_tool.py), ignores ici ---
    "38ambushalley": ("38ambushalley", "38 Ambush Alley"), "bluethunder": ("bluethunder", "Blue Thunder"),
    "hydrosub2021": ("hydrosub2021", "Hydrosub 2021"), "popsghostly": ("popsghostly", "The Rescue of Pops Ghostly"),
    "sonicfury": ("sonicfury", "Sonic Fury"),
}


# ---------------------------------------------------------------------------
# Catalogue de tous les jeux laserdisc connus (dumpes ou non)
#   kind : core    jouable dans ce core (driver ROM Z80)
#          daphne  driver ROM dans Daphne/Hypseus, pas encore dans ce core
#          mame    materiel emule seulement par MAME
#          singe   jeu Singe (arcade ou portage, paquet .gwlp)
#          home    console de salon (ActionMax...), joue via Singe
#          fan     jeu Singe amateur (depot hypseus_singe_data)
#          video   aucun emulateur connu : video seule
#          lost    prototype / jamais dumpe / disque introuvable
#   dump : yes, partial, no, ? (inconnu)
# ---------------------------------------------------------------------------
CATALOG = [
    # id, titre, annee, fabricant, kind, dump, alias (noms de fichiers/dossiers)
    # --- arcade : Cinematronics / Leland ---
    ("lair", "Dragons Lair", 1983, "Cinematronics", "core", "yes", "lair_f lair_e lair_a lair_b lair_c lair_d lair_d2 lair_x lair_n1 lairalt dlair dlairf dlaire dlaird dlairc dlairb dlaira dlair_2 dlair_1"),
    ("laireuro", "Dragons Lair (Atari Europe)", 1983, "Atari / Cinematronics", "daphne", "yes", "lair_ita dleuro dleuroalt dlital"),
    ("dle11", "Dragons Lair (Enhancement v1.1)", 2000, "Dave Hallock (hack)", "core", "yes", ""),
    ("dle20", "Dragons Lair (Enhancement v2.0)", 2004, "Dave Hallock (hack)", "core", "yes", ""),
    ("dle21", "Dragons Lair (Enhancement v2.1)", 2008, "Dave Hallock (hack)", "core", "yes", "dle2"),
    ("ace", "Space Ace", 1983, "Cinematronics", "core", "yes", "ace_a ace_a2 spaceace spaceacea spaceacea2"),
    ("aceeuro", "Space Ace (Atari Europe)", 1984, "Atari / Cinematronics", "daphne", "yes", "spaceaceeuro"),
    ("sae", "Space Ace (Enhancement)", 2005, "Dave Hallock (hack)", "core", "yes", ""),
    ("ace91", "Space Ace 91", 1991, "Leland", "core", "yes", "ace91_euro"),
    ("lair2", "Dragons Lair II - Time Warp", 1991, "Leland", "core", "yes", "lair2_211 lair2_300 lair2_314 lair2_315 lair2_316_euro lair2_318 lair2_319_euro lair2_319_span"),
    # --- arcade : Sega ---
    ("astron", "Astron Belt", 1983, "Sega", "core", "yes", "astronp"),
    ("galaxy", "Galaxy Ranger", 1983, "Bally Midway / Sega", "core", "yes", "galaxyp galaxyr galaxyrp"),
    ("blazer", "Star Blazer", 1983, "Sega", "core", "yes", "sblazerp"),
    ("gpworld", "GP World", 1984, "Sega", "core", "yes", ""),
    ("albegas", "Albegas / Cybernaut", 1983, "Sega", "lost", "?", "cybernaut"),
    ("timetrav", "Time Traveler", 1991, "Virtual Image / Sega", "singe", "yes", "timetraveler timetrv timetrv2"),
    # --- arcade : Data East ---
    ("bega", "Begas Battle", 1983, "Data East", "core", "yes", "begar1 begas begas1"),
    ("cobra", "Cobra Command", 1984, "Data East", "core", "yes", "cobraab cobraconv cobram3 cobraa cobraseg cobram3a"),
    ("thunderstorm", "Thunder Storm", 1984, "Data East", "video", "?", "tstorm"),
    ("roadblaster", "Road Blaster", 1985, "Data East", "core", "yes", "rb roadblst roadavenger rblaster"),
    ("genmataisen", "Genma Taisen", 1983, "Data East", "lost", "?", "genma"),
    # --- arcade : Konami, Taito, Funai, Universal ---
    ("badlands", "Badlands", 1984, "Konami", "core", "yes", "badlandp kbadlands kbadlandsh"),
    ("mjscramble", "Michael Jackson in Scramble Training", 1993, "Sega (AS-1)", "video", "?", "as1 as1a as1b as1c"),
    ("maxmile", "Max Mile", 1984, "Konami", "lost", "?", ""),
    ("lgp", "Laser Grand Prix", 1983, "Taito", "daphne", "partial", "lasergp lgpalt"),
    ("cosmoscircuit", "Cosmos Circuit", 1984, "Taito", "lost", "?", ""),
    ("hayate", "Ninja Hayate", 1984, "Taito", "singe", "yes", "nhayate hayate-hd hayatepsx"),
    ("timegal", "Time Gal", 1985, "Taito", "singe", "yes", ""),
    ("starblazers", "Space Battleship Yamato", 1985, "Taito", "singe", "yes", "yamato"),
    ("esh", "Eshs Aurunmilla", 1984, "Funai / Gakken", "core", "yes", "eshalt eshalt2 eshfix7 aurunmilla esh_aurunmilla esha eshb"),
    ("interstellar", "Interstellar", 1983, "Funai", "core", "yes", "inter istellar"),
    ("sdq", "Super Don Quix-ote", 1984, "Universal", "core", "yes", "superdon sdqshort sdqshortalt superdq super_don_quix-ote superdqs superdqa"),
    ("topgear", "Top Gear", 1984, "Universal", "lost", "?", "topgear2"),
    ("captainzapp", "Captain Zapp", 1985, "Universal", "lost", "?", ""),
    # --- arcade : Stern, Mylstar, Williams, Atari, Simutrek, autres ---
    ("cliff", "Cliff Hanger", 1983, "Stern", "core", "yes", "cliffalt cliffalt2 cliff_ox cliffhanger cliffhgr cliffhgra cliffhgra2"),
    ("gtg", "Goal to Go", 1983, "Stern", "daphne", "partial", "goaltogo"),
    ("goldmedal", "Gold Medal with Bruce Jenner", 1984, "Stern", "lost", "?", ""),
    ("mach3", "M.A.C.H. 3", 1983, "Mylstar", "core", "yes", "mach3a mach3b"),
    ("uvt", "Us vs. Them", 1984, "Mylstar", "core", "yes", "usvsthem"),
    ("starrider", "Star Rider", 1983, "Williams", "daphne", "partial", "starridr starridrp3"),
    ("firefox", "Firefox", 1984, "Atari", "core", "yes", "firefoxa"),
    ("bsg", "Battlestar Galactica", 1984, "Atari", "lost", "?", "battlestar"),
    ("roadrunnerld", "Road Runner (laserdisc)", 1984, "Atari", "lost", "?", ""),
    ("cubeqst", "Cube Quest", 1983, "Simutrek", "core", "yes", "cubequest cubeqsta"),
    ("tq", "Thayers Quest", 1984, "RDI Video Systems", "core", "yes", "tq_alt tq_swear thayers thayersa"),
    ("quarterh", "Quarter Horse", 1983, "Electro-Sport", "video", "?", "quarterhorse"),
    ("casinostrip", "Casino Strip", 1984, "Status Games", "video", "?", "cstrip"),
    ("nflfoot", "NFL Football", 1983, "Bally Midway", "video", "?", "nflfootball"),
    ("visnqust", "Vision Quest", 1992, "Kramer Manufacturing / Nova", "mame", "?", "visionquest"),
    ("atomiccastle", "Atomic Castle", 1984, "Laserdisc Computer Systems", "lost", "?", ""),
    ("eon", "Eon and the Time Tunnel", 1983, "Laserdisc Computer Systems", "lost", "?", ""),
    ("pitchman", "Pitchman", 1983, "Laserdisc Computer Systems", "lost", "?", ""),
    ("spectrefiles", "The Spectre Files - Deathstalker", 1987, "Midway", "lost", "?", "deathstalker"),
    ("freedomfighter", "Freedom Fighter", 1987, "Millennium Games", "singe", "yes", ""),
    ("revlatns", "Revelations", 1991, "Nova Productions", "mame", "?", "revelations"),
    ("istellar2", "Inter Stellar Zangus (Laser Fantasy vol. 2)", 1984, "Funai / Gakken", "mame", "?", "zangus"),
    ("gal3", "Project Dragoon", 1990, "Namco", "mame", "partial", "projectdragoon dragoon"),
    ("zolgear", "Attack of the Zolgear", 1994, "Namco", "video", "?", "attackofthezolgear"),
    ("ldmahjong4", "LD Mahjong 4 Shabon-Dama", 1990, "Nichibutsu", "video", "?", ""),
    # --- American Laser Games et autres jeux au pistolet ---
    ("maddog", "Mad Dog McCree", 1990, "American Laser Games", "singe", "yes", "maddog-hd maddog_hd maddoga"),
    ("johnnyrock", "Who Shot Johnny Rock", 1991, "American Laser Games", "singe", "yes", "johnnyrock-hd wsjr_hd wsjr"),
    ("maddog2", "Mad Dog II The Lost Gold", 1992, "American Laser Games", "singe", "yes", "maddog2-hd maddog2_hd"),
    ("spacepirates", "Space Pirates", 1992, "American Laser Games", "singe", "yes", "spacepirates-hd space_pirates_hd spacepir"),
    ("gallagher", "Gallaghers Gallery", 1992, "American Laser Games", "singe", "yes", "gallgall"),
    ("crimepatrol", "Crime Patrol", 1993, "American Laser Games", "singe", "yes", "crimepatrol-hd cp_hd crimepat"),
    ("drugwars", "Crime Patrol 2 - Drug Wars", 1993, "American Laser Games", "singe", "yes", "drugwars-hd cp2dw_hd crimep2"),
    ("lbh", "The Last Bounty Hunter", 1994, "American Laser Games", "singe", "yes", "lbh-hd lbh_hd lastbh"),
    ("fastdraw", "Fast Draw Showdown", 1995, "American Laser Games", "singe", "yes", ""),
    ("oldtucson", "Shootout at Old Tucson", 1994, "American Laser Games", "lost", "?", ""),
    ("cops", "Cops", 1994, "Atari Games / Nova", "singe", "yes", "copsuk"),
    ("platoon", "Platoon", 1995, "Nova", "singe", "yes", "aplatoon"),
    ("streetviper", "Street Viper", 1994, "Nova", "video", "?", "sviper"),
    ("marbvice", "Marbella Vice", 1994, "Picmatic", "singe", "yes", "marbellavice marvice"),
    ("tierras", "Tierras Salvajes", 1995, "Picmatic", "singe", "yes", "tierrassalvajes tierras100hz"),
    ("zorton", "Zorton Brothers", 1993, "Web Picmatic", "mame", "?", "zortonbrothers zortonbros losjusticieros zortonbr"),
    # --- consoles de salon (Singe) ---
    ("38ambushalley", "38 Ambush Alley", 1987, "ActionMax", "home", "yes", ""),
    ("bluethunder", "Blue Thunder", 1987, "ActionMax", "home", "yes", ""),
    ("hydrosub2021", "Hydrosub 2021", 1987, "ActionMax", "home", "yes", ""),
    ("popsghostly", "The Rescue of Pops Ghostly", 1987, "ActionMax", "home", "yes", ""),
    ("sonicfury", "Sonic Fury", 1987, "ActionMax", "home", "yes", ""),
    ("captainpower", "Captain Power", 1987, "Mattel (VHS)", "home", "yes", "captain_power"),
    ("videodriver", "Video Driver", 1988, "View-Master (VHS)", "home", "yes", "video_driver"),
    # --- jeux Singe amateurs (hypseus_singe_data) ---
    ("chantze", "Chantzes Stone", 1985, "unreleased arcade prototype (Cashing Stone)", "singe", "yes", "chantze_hd chantzehd chantze-hd strahl"),
    ("triad", "Triad Stone", 1995, "Pioneer LaserActive MegaLD (also Strahl, 3DO/Saturn)", "singe", "yes", "triad_hd triad-hd"),
    ("dle_singe", "Dragons Lair Enhanced (Singe)", 0, "Singe homebrew", "fan", "yes", "dle"),
    ("sae_singe", "Space Ace Enhanced (Singe)", 0, "Singe homebrew", "fan", "yes", ""),
    ("dl2e", "Dragons Lair II Enhanced", 0, "Singe homebrew", "fan", "yes", ""),
    ("dltv", "Dragons Lair TV", 0, "Singe homebrew", "fan", "yes", "dl_tv"),
    ("dlclassic", "Dragons Lair Classic", 0, "Singe homebrew", "fan", "yes", "dragons_lair_classic"),
    ("sae_singe", "Space Ace Enhanced (Singe)", 0, "Singe homebrew", "fan", "yes", ""),
    ("cliff_singe", "Cliff Hanger HD (Singe)", 0, "Singe homebrew", "fan", "yes", ""),
    ("altered_carbon", "Altered Carbon", 0, "Singe homebrew", "fan", "yes", "alteredcarbon carbon"),
    ("arcadex1", "Arcade Xperience Vol.1", 0, "Singe homebrew", "fan", "yes", "arcade_xperience_vol1"),
    ("arcadex2", "Arcade Xperience Vol.2", 0, "Singe homebrew", "fan", "yes", "arcade_xperience_vol2"),
    ("arcadex3", "Arcade Xperience Vol.3", 0, "Singe homebrew", "fan", "yes", "arcade_xperience_vol3"),
    ("asterix", "Asterix", 0, "Singe homebrew", "fan", "yes", ""),
    ("astroboy", "Astro Boy", 0, "Singe homebrew", "fan", "yes", ""),
    ("daitarn", "Daitarn 3", 0, "Singe homebrew", "fan", "yes", "daitarn_3"),
    ("danmachi", "Danmachi", 0, "Singe homebrew", "fan", "yes", ""),
    ("dragontrainer", "Dragon Trainer", 0, "Singe homebrew", "fan", "yes", "dragon"),
    ("friday13", "Friday the 13th", 0, "Singe homebrew", "fan", "yes", "f13"),
    ("fireandice", "Fire and Ice", 0, "Singe homebrew", "fan", "yes", "fire_and_ice"),
    ("elmstreet", "A Nightmare on Elm Street", 0, "Singe homebrew", "fan", "yes", "freddy"),
    ("mononoke", "Princess Mononoke", 0, "Singe homebrew", "fan", "yes", ""),
    ("oeil", "Oeil pour Oeil", 0, "Singe homebrew", "fan", "yes", "oeil-pour-oeil"),
    ("pussinboots", "Puss in Boots", 0, "Singe homebrew", "fan", "yes", "puss_in_boots"),
    ("samuraijack", "Samurai Jack", 0, "Singe homebrew", "fan", "yes", "jack samurai_jack"),
    ("secretofnimh", "The Secret of NIMH", 0, "Singe homebrew", "fan", "yes", ""),
    ("sonic1996", "Sonic the Hedgehog (1996)", 0, "Singe homebrew", "fan", "yes", "sonic_the_hedgehog_1996"),
    ("starshiptroopers", "Starship Troopers", 0, "Singe homebrew", "fan", "yes", ""),
    ("suckerpunch", "Sucker Punch", 0, "Singe homebrew", "fan", "yes", ""),
    ("sugarrush", "Sugar Rush", 0, "Singe homebrew", "fan", "yes", "sugar_rush"),
    ("titanae", "Titan A.E.", 0, "Singe homebrew", "fan", "yes", "titan_ae"),
    ("tron", "Tron", 0, "Singe homebrew", "fan", "yes", ""),
    ("venuswars", "Venus Wars", 0, "Singe homebrew", "fan", "yes", "venus_wars"),
    ("johnnyrocknoir", "Johnny Rock Noir", 0, "Singe homebrew", "fan", "yes", ""),
    ("conan", "Future Boy Conan", 0, "Singe homebrew", "fan", "yes", "future_boy"),
    ("bd13", "BD13", 0, "Singe homebrew (Kimmy)", "fan", "yes", ""),
    ("fbc", "FBC", 0, "Singe homebrew (Kimmy)", "fan", "yes", ""),
    ("mazinga", "Mazinga", 0, "Singe homebrew (Kimmy)", "fan", "yes", ""),
    ("cracke", "Cracke", 0, "Singe homebrew", "fan", "yes", ""),
    ("scrat", "Scrat", 0, "Singe homebrew", "fan", "yes", ""),
    ("rollercoaster", "Roller Coaster", 0, "Singe homebrew (non-QTE)", "fan", "yes", "roller_coaster"),
    ("survival", "Survival", 0, "Singe homebrew (non-QTE)", "fan", "yes", ""),
    ("rick", "Rick", 0, "Singe homebrew (non-QTE)", "fan", "yes", ""),
    ("spacerocks", "Space Rocks", 0, "Singe homebrew (non-QTE)", "fan", "yes", ""),
    ("typingmd2", "Typing MD2", 0, "Singe homebrew (non-QTE)", "fan", "yes", "typing-md2"),
    ("minesweeper", "Minesweeper", 0, "Singe homebrew (non-QTE)", "fan", "yes", ""),
]

KIND_TEXT = {
    "core":   "playable in this core (ROM driver)",
    "daphne": "Daphne/Hypseus ROM game - not emulated by this core yet (video only)",
    "mame":   "MAME-only hardware - video only on the console",
    "singe":  "Singe game - needs a .gwlp pack (gwld_tool.py --singe)",
    "home":   "home system game played through Singe - needs a .gwlp pack",
    "fan":    "Singe homebrew - needs a .gwlp pack",
    "video":  "no emulator known - video only",
    "lost":   "prototype / not dumped - a video of it would be a rare find",
}

ROMS_TEXT = {
    "core": "ROMs needed in /bios/laserdisc/<id>/", "daphne": "ROMs needed (not used by the core yet)",
    "mame": "MAME ROMs exist (not needed: video only)", "singe": "no ROMs (Singe scripts)",
    "home": "no ROMs (Singe scripts)", "fan": "no ROMs (Singe scripts)", "video": "no ROMs (video only)", "lost": "-",
}

CAT_BY_ID = {}
for _e in CATALOG:
    for _k in [_e[0]] + _e[6].split():
        CAT_BY_ID.setdefault(_k.lower(), _e)
for _e in CATALOG:
    # chaque id et alias reconnu, sans changer les titres deja utilises par KNOWN
    for _k in [_e[0]] + _e[6].split():
        KNOWN.setdefault(_k.lower(), (_e[0], _e[1]))


ROM_KINDS = ("core", "daphne", "mame")
ACTIONMAX_IDS = {"38ambushalley", "bluethunder", "hydrosub2021", "popsghostly", "sonicfury"}


def disc_fps_for(gid, video_fps):
    """Cadence des numeros d'image du disque. Les jeux a ROM (Daphne, MAME) numerotent
    leur disque NTSC a 29,97 i/s, meme si la video .m2v est en 23,976 (film sans pulldown) :
    Hypseus convertit image disque -> image video par ce rapport. Les jeux Singe gardent
    la cadence de leur video."""
    e = catalog_entry(gid)
    if e and e[0] in ("lair", "dle11", "dle20", "dle21", "ace", "sae"):
        return 23976           # disque Cinematronics numerote en images de film (Hypseus : 23,976)
    if e and e[0] == "laireuro":
        return 25000
    return 29970 if (e and e[4] in ROM_KINDS) else video_fps


def catalog_entry(gid):
    """Entree du catalogue pour un identifiant (ou un alias)."""
    g = str(gid).lower()
    if g in CAT_BY_ID:
        return CAT_BY_ID[g]
    k = KNOWN.get(g)
    return CAT_BY_ID.get(k[0].lower()) if k else None


def print_catalog():
    order = ["core", "daphne", "mame", "singe", "home", "fan", "video", "lost"]
    print(f"{len(CATALOG)} known laserdisc games\n")
    for kd in order:
        rows = [e for e in CATALOG if e[4] == kd]
        print(f"== {KIND_TEXT[kd]} - {ROMS_TEXT[kd]} ({len(rows)})")
        for e in rows:
            print(f"   {e[0]:<16} {e[1]:<42} {e[2] or '  - '}  {e[3]:<28} dump: {e[5]}")
        print()


# ---------------------------------------------------------------------------
def is_num(s):
    return s.lstrip("-").isdigit()


def _find_dir(bd, rel):
    """Dossier des videos indique en 1re ligne du framefile. Selon l'emulateur,
    il est relatif au framefile, au dossier courant ou a la racine de
    l'emulateur (DaphneX : ".\\mpeg\\ace") : on essaie tout."""
    rel = rel.replace("\\", "/").strip()
    cands = [os.path.join(bd, rel), rel]
    d = os.path.abspath(bd)
    for _ in range(6):
        d = os.path.dirname(d)
        cands.append(os.path.join(d, rel))
    cands.append(bd)                     # en dernier recours : a cote du framefile
    for c in cands:
        if os.path.isdir(c):
            return os.path.normpath(c)
    return os.path.normpath(bd)


def _find_file(d, name):
    """Fichier dans d, sans tenir compte des majuscules/minuscules."""
    p = os.path.normpath(os.path.join(d, name.replace("\\", "/")))
    if os.path.isfile(p):
        return p
    folder, base = os.path.split(p)
    try:
        for f in os.listdir(folder):
            if f.lower() == base.lower():
                return os.path.join(folder, f)
    except OSError:
        pass
    return None


def parse_ff(p, missing=None):
    """Lecture du framefile -> liste triee de (image disque, chemin video).
    missing : liste ou ranger les videos citees mais introuvables."""
    bd = os.path.dirname(p)
    try:
        ls = [l.strip() for l in open(p, encoding="utf-8", errors="ignore") if l.strip()]
    except OSError:
        return []
    if not ls:
        return []
    fp = ls[0].split(None, 1)
    if len(fp) == 2 and is_num(fp[0]):
        sd, es = bd, ls
    else:
        sd, es = _find_dir(bd, ls[0]), ls[1:]
    cs = []
    for l in es:
        ps = l.split(None, 1)
        if len(ps) == 2 and is_num(ps[0]) and ps[1].strip().lower().endswith(VIDEO_EXT):
            name = ps[1].strip()
            vp = _find_file(sd, name)
            if not vp:
                # chemins ecrits depuis le dossier de l'emulateur (ex. Crime Patrol :
                # "./" puis "cdrom/a_cpintro.m2v" dans cdrom/crimepatrol.txt)
                d = sd
                for _ in range(3):
                    d = os.path.dirname(d)
                    vp = _find_file(d, name)
                    if vp:
                        break
            if not vp:
                vp = _find_file(bd, os.path.basename(name.replace("\\", "/")))
            if vp:
                cs.append((int(ps[0]), vp))
            elif missing is not None:
                missing.append(os.path.join(sd, ps[1].strip()))
    return cs


def _has_singe_scripts(d):
    """Scripts Singe livres dans ce dossier (.singe, ou zip contenant singe/...)."""
    import zipfile
    try:
        names = os.listdir(d)
    except OSError:
        return False
    if any(n.lower().endswith(".singe") for n in names):
        return True
    for n in names:
        if n.lower().endswith(".zip"):
            try:
                with zipfile.ZipFile(os.path.join(d, n)) as z:
                    if any(i.filename.lower().endswith(".singe") for i in z.infolist()):
                        return True
            except (OSError, zipfile.BadZipFile):
                pass
    return False


def identify(path):
    """(identifiant, titre). Un jeu a ROM du catalogue livre avec des scripts Singe (ex. SAe, DLe =
    remakes Singe des Enhancement de Dragon's Lair / Space Ace) devient son entree "<id>_singe"."""
    gid, tit = _identify(path)
    ce = catalog_entry(gid)
    if ce and ce[4] in ROM_KINDS and _has_singe_scripts(os.path.dirname(os.path.abspath(path))):
        alt = CAT_BY_ID.get(ce[0] + "_singe")
        if alt:
            return alt[0], alt[1]
    return gid, tit


def _identify(path):
    """(identifiant, titre) : liste connue, sinon nom du framefile tel quel."""
    stem = os.path.splitext(os.path.basename(path))[0]
    folder = os.path.basename(os.path.dirname(os.path.abspath(path)))
    folder = folder[:-7] if folder.lower().endswith(".daphne") else folder
    for k in (stem.lower(), folder.lower()):
        if k in KNOWN:
            return KNOWN[k]
    # noms des paquets recents (HayateHD, TimegalHD, "Ninja Hayate HD", CP2DW_HD...) : sans
    # ponctuation ni suffixe HD / MP, et aussi par le titre du catalogue
    parent = os.path.basename(os.path.dirname(os.path.dirname(os.path.abspath(path))))
    for k in (stem, folder, parent):
        hit = known_norm(k)
        if hit:
            return hit
    return stem, stem


_KNOWN_NORM = None


def known_norm(name):
    """(id, titre) pour un nom ecrit autrement (casse, espaces, tirets, suffixe HD/MP) ; None sinon."""
    global _KNOWN_NORM
    if _KNOWN_NORM is None:
        _KNOWN_NORM = {}
        for k, v in KNOWN.items():
            _KNOWN_NORM.setdefault(_snorm(k), v)
        for e in CATALOG:
            _KNOWN_NORM.setdefault(_snorm(e[1]), KNOWN.get(e[0].lower(), (e[0], e[1])))
    k = _snorm(name)
    for cand in (k, re.sub(r"(hd|mp|sd|psx)+$", "", k)):
        if len(cand) >= 3 and cand in _KNOWN_NORM:
            return _KNOWN_NORM[cand]
    return None


def src_fps_milli(vp):
    """Cadence des IMAGES de la source. r_frame_rate donne 59,94 pour un MPEG-2 entrelace
    (cadence des trames) alors que les numeros d'image du disque comptent a 29,97 :
    on prend avg_frame_rate quand il est valable (Mad Dog II : index faux d'un facteur 2)."""
    r = subprocess.run(("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                        "stream=r_frame_rate,avg_frame_rate", "-of", "default=nw=1", vp),
                       capture_output=True, text=True)
    rates = {}
    for line in r.stdout.splitlines():
        k, _, v = line.partition("=")
        try:
            n, d = v.strip().split("/")
            if int(d):
                rates[k.strip()] = int(round(int(n) / int(d) * 1000))
        except Exception:
            pass
    rf, af = rates.get("r_frame_rate", 0), rates.get("avg_frame_rate", 0)
    if af and rf and 1.9 < rf / af < 2.1:
        return af                      # MPEG-2 entrelace : r = cadence des trames
    if af and rf and abs(rf - af) > 100:
        # flux MPEG-2 brut (.m2v sans duree) : avg_frame_rate est une supposition de ffprobe
        # (Time Gal Singe 1 : avg 25 alors que le flux est a 29,97 -> index faux, comme
        # Crime Patrol 2 / Last Bounty Hunter) : la cadence declaree du flux fait foi
        return rf
    if af and 10000 <= af <= 61000:
        return af
    return rf


def video_size(vp):
    r = subprocess.run(("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                        "stream=width,height", "-of", "csv=p=0", vp), capture_output=True, text=True)
    try:
        w, h = r.stdout.strip().split(",")[:2]
        return int(w), int(h)
    except Exception:
        return 0, 0


def video_filter(vp):
    """Filtre ffmpeg -> 320x240, 24 i/s. Les videos extraites d'un CHD de MAME
    (720x524 entrelace, avec les lignes VBI en haut) sont desentrelacees et recadrees
    sur les 480 lignes visibles. Le JPEG est toujours en 4:2:0 (seul format que le
    decodeur materiel de la console accepte en 320x240)."""
    w, h = video_size(vp)
    pre = ""
    if 520 <= h <= 530:                # 524/525 lignes : image disque brute du CHD
        pre = f"yadif=0,crop={w}:480:0:44,"
    elif h and w * 3 > h * 4 * 1.15:   # video large (16:9, ex. versions HD des jeux ALG)
        cw = active_width(vp, w, h)
        box = active_box(vp, w, h)
        if box:                        # image entouree de noir des 4 cotes (Cops : place du cadre d'Hypseus)
            pre = "crop=%d:%d:%d:%d," % box
            print(f"  video {w}x{h} : bords noirs retires -> {box[0]}x{box[1]}")
        elif cw < w:                     # image 4:3 entre deux bandes noires : on garde le centre
            pre = f"crop={cw}:{h}:{(w - cw) // 2 // 2 * 2}:0,"
            print(f"  video {w}x{h} : bandes noires retirees -> {cw}x{h}")
        else:
            print(f"  attention : video {w}x{h} en 16:9 sans bandes noires, ramenee a 4:3 (image comprimee)")
    return f"{pre}fps={OUT_FPS},scale=320:240:flags=lanczos"


def active_box(vp, w, h):
    """(l, h, x, y) de l'image si elle est entouree de noir des quatre cotes, sinon None."""
    x0, y0, x1, y1 = w, h, 0, 0
    for t in (60, 300, 600, 900, 1200, 1500):
        r = subprocess.run(("ffmpeg", "-v", "info", "-nostats", "-ss", str(t), "-i", vp, "-t", "4", "-an",
                            "-vf", "cropdetect=limit=24:round=2:reset=0", "-f", "null", "-"),
                           capture_output=True, text=True)
        for m in re.finditer(r"crop=([0-9]+):([0-9]+):([0-9]+):([0-9]+)", r.stderr):
            cw, ch, cx, cy = map(int, m.groups())
            if cw > 0 and ch > 0:
                x0, y0, x1, y1 = min(x0, cx), min(y0, cy), max(x1, cx + cw), max(y1, cy + ch)
    if x1 - x0 < w * 0.3 or y1 - y0 < h * 0.3 or x1 - x0 > w * 0.9 or y1 - y0 > h * 0.9:
        return None
    if x0 < w * 0.05 or y0 < h * 0.05:
        return None
    return x1 - x0, y1 - y0, x0, y0


def active_width(vp, w, h):
    """Largeur utile d'une video large : detecte des bandes noires a gauche et a droite
    (ffmpeg cropdetect sur quelques passages). Rend w si l'image occupe toute la largeur."""
    best = 0
    for t in (60, 300, 900):
        r = subprocess.run(("ffmpeg", "-v", "info", "-nostats", "-ss", str(t), "-i", vp, "-t", "4", "-an",
                            "-vf", "cropdetect=limit=24:round=2:reset=0", "-f", "null", "-"),
                           capture_output=True, text=True)
        for m in re.finditer(r"crop=(\d+):(\d+):(\d+):(\d+)", r.stderr):
            best = max(best, int(m.group(1)))
    if not best or best > w * 0.9:
        return w
    four3 = h * 4 // 3 // 2 * 2
    return max(best, min(four3, w))


def count_frames(vp):
    r = subprocess.run(("ffmpeg", "-v", "error", "-nostats", "-i", vp, "-an", "-vf", f"fps={OUT_FPS}",
                        "-f", "null", "-", "-progress", "pipe:1"), capture_output=True, text=True)
    n = 0
    for line in r.stdout.splitlines():
        if line.startswith("frame="):
            n = int(line.split("=", 1)[1] or 0)
    return n


def write_gwli(path, segs, note=""):
    lines = ["gwli 1"] + ([f"# {note}"] if note else []) + [f"fps {OUT_FPS * 1000}"]
    lines += [f"seg {d} {i} {n} {f}" for d, i, n, f in segs]
    open(path, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")


def gwld_header(path):
    with open(path, "rb") as f:
        magic, ver, nf, off0 = struct.unpack("<4sIIi", f.read(16))
    return (nf, off0) if magic == b"GWLD" and ver in (1, 3) else (None, None)


def clear_dir(d):
    os.makedirs(d, exist_ok=True)
    for f in os.listdir(d):
        os.remove(os.path.join(d, f))


# ---------------------------------------------------------------------------
# Videos sans framefile (CHD de MAME) et fichier .vbi
# ---------------------------------------------------------------------------
def _pic(code):
    """Numero d'image CAV d'un code VBI Philips (0xF<5 chiffres BCD>), sinon None."""
    if code & 0xF00000 != 0xF00000:
        return None
    n = (code >> 16) & 7
    for sh in (12, 8, 4, 0):
        d = (code >> sh) & 15
        if d > 9:
            return None
        n = n * 10 + d
    return n


def vbi_frames(path):
    """Fichier .vbi (16 octets par trame : numero 24 bits, drapeau blanc,
    lignes 16, 17, 18 et 17/18 du VBI) -> {image video: image disque}."""
    data = open(path, "rb").read()
    m = {}
    for o in range(0, len(data) - 15, 16):
        field = (data[o] << 16) | (data[o + 1] << 8) | data[o + 2]
        for k in (13, 10, 7):                  # 17/18, 18, 17
            c = (data[o + k] << 16) | (data[o + k + 1] << 8) | data[o + k + 2]
            p = _pic(c)
            if p is not None:
                m.setdefault(field // 2, p)
                break
    return m, len(data) // 32


def vbi_segments(vbi, nf, src_milli):
    """Segments gwli (disque, index, nombre, i/s) pour une video convertie d'un bloc."""
    m, nsrc = vbi_frames(vbi)
    if not m:
        return None
    keys = sorted(m)
    nsrc = max(nsrc, keys[-1] + 1)
    # image disque de chaque image video (trous completes par extrapolation)
    runs, cur = [], None
    first = keys[0]
    last_f, last_d = first, m[first]
    for f in range(nsrc):
        if f in m:
            last_f, last_d = f, m[f]
        d = (last_d + f - last_f) if f >= first else (m[first] - (first - f))
        if cur is None or d - f != cur[1] - cur[0]:
            cur = [f, d]
            runs.append(cur)
    segs = []
    for j, (f0, d0) in enumerate(runs):
        f1 = runs[j + 1][0] if j + 1 < len(runs) else nsrc
        i0 = round(f0 * OUT_FPS * 1000 / src_milli)
        i1 = nf if j + 1 == len(runs) else round(f1 * OUT_FPS * 1000 / src_milli)
        i1 = min(i1, nf)
        if i1 <= i0:
            continue
        ds = d0 + round(i0 * src_milli / (OUT_FPS * 1000) - f0)
        segs.append((ds, i0, i1 - i0, src_milli))
    if segs:
        segs[0] = (segs[0][0] - segs[0][1] if segs[0][1] else segs[0][0], 0,
                   segs[0][2] + segs[0][1], segs[0][3])
    return segs


def parse_ff_names(p):
    """Framefile lu sans verifier les videos : [(image disque, nom de video)]."""
    try:
        if os.path.getsize(p) > 256 * 1024:
            return []
        ls = [l.strip() for l in open(p, encoding="utf-8", errors="ignore") if l.strip()]
    except OSError:
        return []
    out = []
    for l in ls:
        ps = l.split(None, 1)
        if len(ps) == 2 and is_num(ps[0]) and ps[1].strip().lower().endswith(VIDEO_EXT):
            out.append((int(ps[0]), ps[1].strip().replace("\\", "/")))
    return out


# ---------------------------------------------------------------------------
# Compte rendu (anglais) et journal .log
# ---------------------------------------------------------------------------
RED, YEL, GRN, CYA, BOLD, RST = "\033[91m", "\033[93m", "\033[92m", "\033[96m", "\033[1m", "\033[0m"
LOG_PATH = os.path.join(OUT_DIR, "gwld_tool.log")

FF_CATS = [
    (re.compile(r"ac-tex damaged|invalid mb type|mb incr damaged|invalid cbp|end mismatch|skip with previntra|"
                r"slice mismatch|concealing|error while decoding|corrupt|damaged|invalid frame dimensions|"
                r"skipped mb|error submitting packet", re.I),
     "damaged MPEG data (ffmpeg concealed it: a few frames may show blocks)"),
    (re.compile(r"does not contain any stream|matches no streams|output file is empty", re.I),
     "no usable stream in the file"),
    (re.compile(r"no such file|could not open|invalid data found|permission denied|end of file", re.I),
     "file unreadable or truncated"),
    (re.compile(r"non[- ]?monotonic|timestamp|pts|dts", re.I),
     "timestamp problems (usually harmless)"),
]
FF_IGNORE = re.compile(r"mvs not available", re.I)


def _enable_ansi():
    if os.name == "nt":
        os.system("")              # active les couleurs ANSI de la console Windows 10+


class Report:
    def __init__(self):
        self.games = []
        self.skipped = []          # (path, reason, known_text)
        self.infos = []            # (path, text)
        self.unknown = []

    def game(self, title, gid, source):
        g = {"title": title, "gid": gid, "source": source, "status": "", "frames": 0,
             "clips": 0, "errors": {}, "examples": {}, "notes": []}
        self.games.append(g)
        return g


def known_text(gid):
    e = catalog_entry(gid)
    if not e:
        return "UNKNOWN game (not in the catalog)"
    return f"known: {e[1]} ({e[2] or '?'}, {e[3]}) - {KIND_TEXT[e[4]]} - {ROMS_TEXT[e[4]]}"


def run_ff(args, g, fname):
    """ffmpeg avec les messages captures, classes et comptes dans le rapport."""
    r = subprocess.run(args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, errors="replace")
    last = None
    for line in r.stderr.splitlines():
        line = line.strip()
        if not line or FF_IGNORE.search(line):
            continue
        m = re.search(r"repeated (\d+) times", line)
        if m:
            if last:
                g["errors"][fname][last] += int(m.group(1))
            continue
        clean = re.sub(r"^\[[^\]]*\]\s*", "", line)
        cat = next((c for rx, c in FF_CATS if rx.search(clean)), "other ffmpeg message")
        g["errors"].setdefault(fname, {}).setdefault(cat, 0)
        g["errors"][fname][cat] += 1
        g["examples"].setdefault((fname, cat), clean[:120])
        last = cat
    return r.returncode


def write_report(rep, scanned):
    W = 78
    ok = [g for g in rep.games if g["status"] in ("converted", "indexed")]
    done = [g for g in rep.games if g["status"] == "already done"]
    bad = [g for g in rep.games if g["status"] == "error"]
    nerr = sum(sum(c.values()) for g in rep.games for c in g["errors"].values())
    L, C = [], []                  # journal (texte brut) / console (couleurs)

    def out(text, color=""):
        L.append(text)
        C.append(color + text + (RST if color else ""))

    out("=" * W)
    out(" GWLD TOOL - CONVERSION REPORT", BOLD)
    out("=" * W)
    out(f"Folder scanned : {scanned}")
    out(f"Converted / indexed : {len(ok)}   Already done : {len(done)}   Failed : {len(bad)}   "
        f"Skipped : {len(rep.skipped)}   ffmpeg messages : {nerr}")
    out("")
    if ok or bad:
        out("--- Games processed in this run " + "-" * (W - 32))
        for g in ok + bad:
            tag, col = ("[FAIL]", RED) if g["status"] == "error" else \
                       (("[WARN]", YEL) if (g["errors"] or g["notes"]) else ("[ OK ]", GRN))
            out(f"{tag} {g['title']} [{g['gid']}] - {g['status']}", col)
            out(f"       {known_text(g['gid'])}")
            out(f"       source: {g['source']}")
            if g["frames"]:
                out(f"       {g['clips']} clip(s), {g['frames']} frames in the .gwld")
            for fname, cats in g["errors"].items():
                for cat, n in cats.items():
                    out(f"       {fname}: {n} x {cat}", YEL)
                    L.append(f"           e.g. \"{g['examples'].get((fname, cat), '')}\"")
            for n in g["notes"]:
                out(f"       note: {n}", YEL)
        out("")
    if done:
        out("--- Already converted (nothing to do) " + "-" * (W - 39))
        for g in done:
            out(f"[DONE] {g['title']} [{g['gid']}]")
        out("")
    if rep.skipped:
        out("--- Skipped / not converted " + "-" * (W - 28))
        for path, why, kt in rep.skipped:
            out(f"[SKIP] {path}", RED)
            out(f"       reason: {why}")
            if kt:
                out(f"       {kt}")
        out("")
    if rep.infos:
        out("--- Remarks " + "-" * (W - 12))
        for path, text in rep.infos:
            out(f"[INFO] {path}: {text}", CYA)
        out("")
    if rep.unknown:
        out("--- Games not in the catalog (names kept as they are) " + "-" * (W - 54))
        out("       " + ", ".join(rep.unknown))
        out("")
    out(f"Full details: {LOG_PATH}")
    print("\n".join(C))
    import datetime
    os.makedirs(OUT_DIR, exist_ok=True)
    with open(LOG_PATH, "w", encoding="utf-8") as f:
        f.write(f"gwld_tool.py log - {datetime.datetime.now():%Y-%m-%d %H:%M:%S}\n")
        f.write("\n".join(L) + "\n")


# ---------------------------------------------------------------------------
# Conversion
# ---------------------------------------------------------------------------
def _outputs(tit):
    return (os.path.join(OUT_DIR, tit + ".gwld"), os.path.join(OUT_DIR, tit + ".txt"),
            os.path.join(OUT_DIR, tit + ".gwli"))


def convert_game(cs, gid, tit, g, vbi=None, note=""):
    """cs : [(image disque, video)].  vbi : index pris dans le fichier .vbi (video seule)."""
    og, ot, oi = _outputs(tit)
    g["clips"] = len(cs)
    if str(gid).lower() in ACTIONMAX_IDS:
        g["status"] = "already done"
        g["notes"].append("Action Max: separate core now, use actionmax_tool.py (Action Max core)")
        print(f"Skipped : {tit} (Action Max : actionmax_tool.py)")
        return
    if os.path.exists(og) and os.path.exists(oi):
        g["status"] = "already done"
        return
    src_list = [src_fps_milli(vp) or 29970 for _, vp in cs]
    disc_list = [disc_fps_for(gid, f) for f in src_list]
    if os.path.exists(og):
        nf, _ = gwld_header(og)
        if vbi:
            segs = vbi_segments(vbi, nf, src_list[0])
        else:
            segs, idx = [], 0
            for (d, vp), sf in zip(cs, disc_list):
                n = count_frames(vp)
                segs.append((d, idx, n, sf))
                idx += n
            if nf != idx:
                g["status"] = "error"
                g["notes"].append(f"the existing .gwld has {nf} frames but the videos give {idx}: index NOT written")
                return
        if not segs:
            segs = [(cs[0][0], 0, nf, disc_list[0])]
        write_gwli(oi, segs, note)
        if not os.path.exists(ot):
            open(ot, "w", encoding="utf-8").write(gid + "\n")
        g["frames"] = nf
        g["status"] = "indexed"
        print(f"Index : {tit}")
        return
    print(f"Converting : {tit} [{gid}] - {len(cs)} clip(s)")
    try:
        _convert(cs, og, ot, oi, gid, g, src_list, disc_list)
        nf, _ = gwld_header(og)
        if vbi:
            segs = vbi_segments(vbi, nf, src_list[0])
            if segs:
                write_gwli(oi, segs, note)
            else:
                g["notes"].append("the .vbi file has no picture numbers: index assumes disc frame 0 at the start")
        elif note:
            txt = open(oi, encoding="utf-8").read().replace("gwli 1\n", f"gwli 1\n# {note}\n", 1)
            open(oi, "w", encoding="utf-8", newline="\n").write(txt)
        g["frames"] = nf
        g["status"] = "converted"
        print(f"   OK : {nf} frames")
    except BaseException as e:
        for p in (og, ot, oi):
            if os.path.exists(p):
                os.remove(p)
        g["status"] = "error"
        if not isinstance(e, Exception):
            raise                                  # Ctrl+C
        g["notes"].append(f"conversion failed: {e}")
        print(f"   {RED}FAILED{RST} : {e}")
    finally:
        shutil.rmtree(TMP_DIR, ignore_errors=True)



def decode_mono(src, g, label, video=False):
    """Son d'un clip en mono 16 bits. Stereo -> mono adaptatif : la ou les deux voies sont en opposition de phase
    (ex. voix du vieil homme de Freedom Fighter : L et R ~1600, L+R ~160), le melange L+R s'annule ; on prend alors
    la voie la plus forte (fondu par blocs de ~46 ms). Sans numpy : melange -ac 1 classique."""
    if os.path.exists(T_AUDIO):
        os.remove(T_AUDIO)
    base = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", src] + (["-vn"] if video else [])
    try:
        import numpy as np
    except ImportError:
        np = None
    if np is not None:
        rc = run_ff(tuple(base + ["-f", "s16le", "-acodec", "pcm_s16le", "-ac", "2", "-ar", str(SR), T_AUDIO]), g, label)
        if os.path.exists(T_AUDIO):
            a = np.fromfile(T_AUDIO, np.int16)
            if a.size >= 2:
                a = a[: a.size // 2 * 2].reshape(-1, 2).astype(np.float32)
                L, R = a[:, 0], a[:, 1]
                mono = (L + R) * 0.5
                B = 1024
                nb = (len(L) + B - 1) // B
                pad = nb * B - len(L)
                el = np.pad(L * L, (0, pad)).reshape(nb, B).mean(1)
                er = np.pad(R * R, (0, pad)).reshape(nb, B).mean(1)
                em = np.pad(mono * mono, (0, pad)).reshape(nb, B).mean(1)
                loud = np.maximum(el, er)
                anti = (em < 0.25 * loud) & (loud > 300.0 ** 2)        # mono > 6 dB sous la voie forte
                if anti.any():
                    one = L if el[anti].sum() >= er[anti].sum() else R
                    w = anti.astype(np.float32)
                    w = np.maximum(w, np.maximum(np.r_[w[1:], 0], np.r_[0, w[:-1]]))   # marge d'un bloc
                    ws = np.interp(np.arange(nb * B), np.arange(nb) * B + B / 2, w)[: len(L)].astype(np.float32)
                    mono = mono * (1 - ws) + one * ws
                    n_anti = int(anti.sum())
                    g["notes"].append(f"{label}: {n_anti * B / SR:.1f} s with opposite-phase channels, kept one channel there")
                return np.clip(mono, -32768, 32767).astype(np.int16).tobytes(), rc
        return b"", rc
    rc = run_ff(tuple(base + ["-f", "s16le", "-acodec", "pcm_s16le", "-ac", "1", "-ar", str(SR), T_AUDIO]), g, label)
    return (open(T_AUDIO, "rb").read() if os.path.exists(T_AUDIO) else b""), rc

def _convert(cs, og, ot, oi, gid, g, src_list, disc_list=None):
    disc_list = disc_list or src_list
    clear_dir(T_FRAMES)
    pcm_all = bytearray()
    segs, idx = [], 0
    for (d, vp), sf in zip(cs, src_list):
        clear_dir(T_CLIP)
        if os.path.exists(T_AUDIO):
            os.remove(T_AUDIO)
        vname = os.path.basename(vp)
        run_ff(("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", vp,
                "-vf", video_filter(vp), "-pix_fmt", "yuvj420p", "-q:v", "6",
                os.path.join(T_CLIP, "c_%06d.jpg")), g, vname)
        cfrs = sorted(os.listdir(T_CLIP))
        if not cfrs:
            raise RuntimeError(f"ffmpeg could not decode any frame from {vname}")
        vb, _ = os.path.splitext(vp)
        need = len(cfrs) * SMP * 2
        cpcm = b""
        if os.path.isfile(vb + ".ogg"):
            aname = os.path.basename(vb + ".ogg")
            cpcm, rc = decode_mono(vb + ".ogg", g, aname)
            if rc != 0 and not cpcm:
                g["notes"].append(f"{aname} could not be read: this clip is silent")
        else:
            # pas de .ogg : on essaie le son de la video elle-meme (mp4...)
            gq = {"notes": [], "errors": {}, "examples": {}}
            try:
                cpcm, _ = decode_mono(vp, gq, vname, video=True)
            except Exception:
                cpcm = b""
            g["notes"].extend(n for n in gq["notes"] if "opposite-phase" in n)
            if not cpcm:
                g["notes"].append(f"no {os.path.basename(vb)}.ogg next to {vname}: this clip is silent")
        if cpcm:
            diff = (len(cpcm) - need) / 2 / SR
            if diff < -1:
                g["notes"].append(f"audio of {vname} is {-diff:.1f} s shorter than the video (end padded with silence)")
            elif diff > 1:
                g["notes"].append(f"audio of {vname} is {diff:.1f} s longer than the video (end cut)")
        cpcm = cpcm[:need] + b"\x00" * max(0, need - len(cpcm))
        pcm_all.extend(cpcm)
        segs.append((d, idx, len(cfrs), disc_list[len(segs)]))
        for cf in cfrs:
            idx += 1
            os.replace(os.path.join(T_CLIP, cf), os.path.join(T_FRAMES, f"f_{idx:06d}.jpg"))
        print(f"   disc {d:>6} -> index {segs[-1][1]:>6}  {len(cfrs):>6} frames  {sf / 1000:.3f} fps  {vname}")

    frs = sorted(os.listdir(T_FRAMES))
    nf = len(frs)
    bpf = SMP * 2
    with open(og, "wb") as out:
        # format v1, numero de depart signe
        out.write(struct.pack("<4sIIi", b"GWLD", 1, nf, cs[0][0]))
        out.write(b"\x00" * (nf * 4))
        offs = []
        for i, fn in enumerate(frs):
            offs.append(out.tell())
            jpg = open(os.path.join(T_FRAMES, fn), "rb").read()
            out.write(struct.pack("<I", len(jpg)))
            out.write(jpg)
            out.write(bytes(pcm_all[i * bpf:(i + 1) * bpf]))
        out.seek(16)
        out.write(struct.pack(f"<{nf}I", *offs))
    open(ot, "w", encoding="utf-8").write(gid + "\n")
    write_gwli(oi, segs)


# ---------------------------------------------------------------------------
# --fix : reparer un .gwld deja converti (images refusees par le decodeur de la console)
# sans repasser par la source (CHD, m2v...) : seules les images fautives sont recompressees.
# ---------------------------------------------------------------------------
def jpeg_info(j):
    """(largeur, hauteur, echantillonnages, progressif) d'un JPEG, ou None."""
    i = 2
    while i + 4 <= len(j):
        if j[i] != 0xFF:
            return None
        m = j[i + 1]
        if m == 0xFF:
            i += 1; continue
        ln = (j[i + 2] << 8) | j[i + 3]
        if m in (0xC0, 0xC1, 0xC2):
            h = (j[i + 5] << 8) | j[i + 6]
            w = (j[i + 7] << 8) | j[i + 8]
            nc = j[i + 9]
            samp = tuple(j[i + 11 + 3 * c] for c in range(nc))
            return w, h, samp, m == 0xC2
        if m == 0xDA:
            return None
        i += 2 + ln
    return None


def jpeg_ok(j):
    inf = jpeg_info(j)
    return bool(inf) and inf[0] <= 320 and inf[1] <= 240 and inf[2] == (0x22, 0x11, 0x11) and not inf[3]


def _fix_frames_pil(jpgs):
    from PIL import Image
    import io
    out = []
    for j in jpgs:
        im = Image.open(io.BytesIO(j))
        im.draft("RGB", (im.width // 2, im.height // 2))     # decodage reduit : bien plus rapide
        im = im.convert("RGB")
        w, h = im.size
        full_h = jpeg_info(j)[1]
        if full_h >= 520:                                      # NTSC 524/525 lignes -> 480 utiles
            keep = h * 480 // full_h
            top = (h - keep) // 2
            im = im.crop((0, top, w, top + keep))
        im = im.resize((320, 240), Image.LANCZOS)
        b = io.BytesIO()
        im.save(b, "JPEG", quality=85, subsampling=2, progressive=False, optimize=False)
        out.append(b.getvalue())
    return out


def _fix_frames_ffmpeg(jpgs):
    import threading
    inf = jpeg_info(jpgs[0])
    vf = ("crop=iw:480," if inf and inf[1] >= 520 else "") + "scale=320:240"
    p = subprocess.Popen(("ffmpeg", "-v", "error", "-f", "image2pipe", "-c:v", "mjpeg", "-i", "-",
                          "-vf", vf, "-pix_fmt", "yuvj420p", "-q:v", "3", "-f", "image2pipe", "-c:v", "mjpeg", "-"),
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    def feed():
        for j in jpgs:
            p.stdin.write(j)
        p.stdin.close()
    th = threading.Thread(target=feed); th.start()
    data = p.stdout.read(); th.join(); p.wait()
    out, i = [], 0
    while True:
        s = data.find(b"\xff\xd8", i)
        if s < 0: break
        e = data.find(b"\xff\xd9", s)
        if e < 0: break
        out.append(data[s:e + 2]); i = e + 2
    if len(out) != len(jpgs):
        raise RuntimeError(f"ffmpeg a rendu {len(out)} images sur {len(jpgs)}")
    return out


def fix_gwld(path):
    with open(path, "rb") as f:
        head = f.read(16)
        if head[:4] == b"GWLK":
            return "lien, ignore"
        magic, ver, nf, off0 = struct.unpack("<4sIIi", head)
        if magic != b"GWLD" or ver not in (1, 3) or nf == 0:
            return f"format non pris en charge (version {ver})" if magic == b"GWLD" else "pas un .gwld"
        offs = struct.unpack(f"<{nf}I", f.read(nf * 4))
        uniq = sorted(set(offs))
        bad = 0
        for o in uniq:
            f.seek(o)
            (n,) = struct.unpack("<I", f.read(4))
            if not jpeg_ok(f.read(n)):
                bad += 1
        if not bad:
            return "OK, rien a faire"
        print(f"   {bad} image(s) sur {len(uniq)} a recompresser...")
        try:
            import PIL  # noqa
            conv = _fix_frames_pil
        except ImportError:
            conv = _fix_frames_ffmpeg
        tmp = path + ".fix.tmp"
        newpos = {}
        with open(tmp, "wb") as out:
            out.write(head)
            out.write(b"\0" * (nf * 4))
            batch, done = [], 0
            def flush():
                nonlocal done
                if not batch: return
                fixed = conv([b[1] for b in batch if b[2]])
                k = 0
                for o, j, isbad, pcm in batch:
                    if isbad:
                        j = fixed[k]; k += 1
                    newpos[o] = out.tell()
                    out.write(struct.pack("<I", len(j))); out.write(j); out.write(pcm)
                done += len(batch)
                print(f"\r   {done}/{len(uniq)}", end="", flush=True)
                batch.clear()
            for o in uniq:
                f.seek(o)
                (n,) = struct.unpack("<I", f.read(4))
                j = f.read(n)
                pcm = f.read(SMP * 2)
                batch.append((o, j, not jpeg_ok(j), pcm))
                if len(batch) >= 500:
                    flush()
            flush()
            print()
            out.seek(16)
            out.write(struct.pack(f"<{nf}I", *(newpos[o] for o in offs)))
    os.replace(tmp, path)
    return f"repare ({bad} images recompressees en 320x240 4:2:0)"


def extract_gwld(path, start_s=0.0, dur_s=120.0):
    """Remet un .gwld en video .mp4 (images JPEG + son) pour la regarder sur PC."""
    import tempfile
    with open(path, "rb") as f:
        head = f.read(16)
        if head[:4] == b"GWLK":
            raise SystemExit("ce .gwld est un lien vers une autre video : extrais la video cible")
        magic, ver, nf, f3 = struct.unpack("<4sIIi", head)
        if magic != b"GWLD":
            raise SystemExit("pas un fichier .gwld")
        if ver in (1, 3):
            fps = 23.976 if ver == 3 else 24.0
            tpos = 16
        elif ver == 2:
            fps_m, _ = struct.unpack("<II", f.read(8))
            fps = (fps_m or 24000) / 1000.0
            tpos = 24 + f3 * 16
        else:
            raise SystemExit(f"version {ver} inconnue")
        f.seek(tpos)
        offs = struct.unpack(f"<{nf}I", f.read(nf * 4))
        a = max(0, int(start_s * fps))
        b = min(nf, a + int(dur_s * fps))
        if a >= b:
            raise SystemExit(f"debut au-dela de la fin (la video dure {nf / fps:.0f} s)")
        print(f"{os.path.basename(path)} : version {ver}, {nf} images a {fps:g} i/s ({nf / fps / 60:.1f} min)")
        print(f"extraction des images {a} a {b - 1} ({(b - a) / fps:.0f} s)...")
        os.makedirs(OUT_DIR, exist_ok=True)
        base = os.path.splitext(os.path.basename(path))[0]
        out = os.path.join(OUT_DIR, f"{base}_extrait_{int(start_s)}s.mp4")
        wav = os.path.join(tempfile.gettempdir(), "gwld_extract.raw")
        # 1) son et images lus en un passage, 2) assemblage par ffmpeg
        tmpj = os.path.join(tempfile.gettempdir(), "gwld_extract.mjpeg")
        with open(tmpj, "wb") as vj, open(wav, "wb") as wa:
            for i in range(a, b):
                f.seek(offs[i])
                (n,) = struct.unpack("<I", f.read(4))
                vj.write(f.read(n))
                wa.write(f.read(SMP * 2))
                if (i - a) % 500 == 0:
                    print(f"\r   {i - a}/{b - a}", end="", flush=True)
        print()
    r = subprocess.run(("ffmpeg", "-v", "error", "-y", "-f", "mjpeg", "-framerate", f"{fps:g}", "-i", tmpj,
                        "-f", "s16le", "-ar", str(SR), "-ac", "1", "-i", wav,
                        "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest", out))
    for x in (tmpj, wav):
        try:
            os.remove(x)
        except OSError:
            pass
    if r.returncode:
        raise SystemExit("ffmpeg a echoue")
    print("OK :", os.path.abspath(out))
    return out


def run_fix(target):
    files = [target] if os.path.isfile(target) else sorted(
        os.path.join(target, f) for f in os.listdir(target) if f.lower().endswith(".gwld"))
    for p in files:
        print(os.path.basename(p))
        try:
            print("   " + fix_gwld(p))
        except Exception as e:
            print("   ERREUR :", e)


# ---------------------------------------------------------------------------
# Solution de secours : chercher les framefiles ailleurs
# ---------------------------------------------------------------------------
SEARCH_SKIP = {OUT_DIR.lower(), ".git", "node_modules", "appdata", "windows", "$recycle.bin",
               "program files", "program files (x86)", "programdata", "_temp"}


def search_roots():
    roots = [os.getcwd()]
    d = os.getcwd()
    for _ in range(2):
        d = os.path.dirname(d)
        roots.append(d)
    for extra in ():
        if os.path.isdir(extra):
            roots.append(extra)
    args = sys.argv[1:]
    for i, a in enumerate(args):
        if a == "--search" and i + 1 < len(args):
            roots.append(args[i + 1])
    seen, out = set(), []
    for r in roots:
        rr = os.path.normcase(os.path.realpath(r))
        if rr not in seen and os.path.isdir(r):
            seen.add(rr)
            out.append(r)
    return out


def index_framefiles(roots, max_files=60000):
    """{nom de video en minuscules: [(framefile, entrees)]} pour tous les .txt trouves."""
    by_video, seen, count = {}, set(), 0
    for root in roots:
        base_depth = root.rstrip("\\/").count(os.sep)
        for r, ds, fs in os.walk(root):
            ds[:] = [x for x in ds if x.lower() not in SEARCH_SKIP and not x.startswith(".")]
            if r.count(os.sep) - base_depth >= 6:
                ds[:] = []
            for fn in fs:
                count += 1
                if count > max_files:
                    return by_video
                if not fn.lower().endswith(".txt"):
                    continue
                p = os.path.join(r, fn)
                rp = os.path.normcase(os.path.realpath(p))
                if rp in seen:
                    continue
                seen.add(rp)
                ents = parse_ff_names(p)
                for _, name in ents:
                    by_video.setdefault(os.path.basename(name).lower(), []).append((p, ents))
    return by_video


def auto_framefile(vp, by_video):
    """Meilleur framefile trouve ailleurs pour cette video : (chemin, clips presents, clips absents)."""
    folder = os.path.dirname(vp)
    best = None
    for ffp, ents in by_video.get(os.path.basename(vp).lower(), []):
        cs, missing = [], []
        for d, name in ents:
            f = _find_file(folder, os.path.basename(name))
            (cs.append((d, f)) if f else missing.append(os.path.basename(name)))
        score = (len(cs), -len(missing))
        if cs and (best is None or score > best[0]):
            best = (score, ffp, cs, missing)
    return (best[1], best[2], best[3]) if best else None


WARNING_TEXT = (
    "WARNING - THIS AUTOMATIC METHOD IS NOT PERFECT.\n"
    "A FRAMEFILE FOUND ONLY BY THE VIDEO FILE NAME MAY BELONG TO ANOTHER DUMP OR ANOTHER\n"
    "ENCODE OF THE DISC (DIFFERENT FIRST FRAME, EXTRA OR MISSING LEAD-IN, CLIPS CUT\n"
    "DIFFERENTLY), SO THE GAME CAN JUMP A FEW FRAMES - OR A WHOLE SCENE - OFF.\n"
    "WHEN NO FRAMEFILE IS FOUND AT ALL, THE VIDEO IS ASSUMED TO START AT DISC FRAME 0,\n"
    "WHICH IS OFTEN WRONG (DRAGON'S LAIR, FOR EXAMPLE, STARTS AT FRAME 151).\n"
    "WATCHING THE VIDEO WILL WORK, BUT ROM AND SINGE GAMES MAY SHOW THE WRONG SCENES.\n"
    "A REAL FRAMEFILE (.TXT) OR A .VBI FILE FROM THE CHD IS ALWAYS BETTER.")


def ask_yes_no(question):
    if "--yes" in sys.argv:
        print(question + " y (--yes)")
        return True
    if not (sys.stdin and sys.stdin.isatty()):
        print(question + " n (not interactive)")
        return False
    while True:
        try:
            a = input(question + " (y/n) : ").strip().lower()
        except EOFError:
            return False
        if a in ("y", "yes", "o", "oui"):
            return True
        if a in ("n", "no", "non", ""):
            return False


# ---------------------------------------------------------------------------
def describe_pending(pending):
    """Videos sans framefile, groupees par dossier, avec le jeu dont il s'agit
    (framefile du meme dossier ou d'un dossier parent, sinon nom du dossier)."""
    groups = {}
    for vp in pending:
        groups.setdefault(os.path.dirname(os.path.abspath(vp)), []).append(vp)
    out, unused = [], []
    for d, vids in sorted(groups.items()):
        game, ff = None, None
        cand = []
        for dd in (d, os.path.dirname(d)):
            try:
                cand += [os.path.join(dd, f) for f in sorted(os.listdir(dd)) if f.lower().endswith(".txt")]
            except OSError:
                pass
        for c in cand:
            cs = parse_ff(c)
            if cs and any(os.path.dirname(os.path.abspath(v)) == d for _, v in cs):
                ff = c
                game = identify(c)[1]
                break
        if not game:
            k = os.path.basename(d).lower()
            game = KNOWN[k][1] if k in KNOWN else None
        names = ", ".join(os.path.basename(v) for v in vids[:3]) + (", ..." if len(vids) > 3 else "")
        if game and ff:
            unused += vids
            out.append(f"   Game: {BOLD}{game}{RST} - {len(vids)} extra video(s) in {d}")
            out.append(f"      ({names})")
            out.append(f"      not listed in its framefile {os.path.basename(ff)}: unused scenes (duplicates")
            out.append(f"      or alternate takes). The game itself is converted from the framefile.")
        elif game:
            out.append(f"   Game: {BOLD}{game}{RST} (from the folder name) - {len(vids)} video(s) in {d}")
            out.append(f"      ({names})")
            out.append(f"      no framefile found for them.")
        else:
            out.append(f"   Unknown game - {len(vids)} video(s) in {d}")
            out.append(f"      ({names})")
            out.append(f"      no framefile found and the folder name is not a known game.")
    return out, unused



def part_title(d, fn, tit, vids):
    """Framefile fn du dossier d : si d'autres framefiles du dossier donnent le meme jeu avec d'autres
    videos, c'est une partie -> "Titre - <titre de la partie>" (sinon None)."""
    others = 0
    for f in os.listdir(d):
        if f == fn or not f.lower().endswith(".txt"):
            continue
        cs = parse_ff(os.path.join(d, f), [])
        if not cs or identify(os.path.join(d, f))[1] != tit:
            continue
        if frozenset(os.path.normcase(os.path.abspath(vp)) for _, vp in cs) != vids:
            others += 1
    if not others:
        return None
    stem = os.path.splitext(fn)[0]
    sub = stem
    for r, _, fs in os.walk(d):
        sp = next((os.path.join(r, f) for f in fs if f.lower() == stem.lower() + ".singe"), None)
        if sp:
            m = re.search(rb'^\s*singeSetGameName\(\s*"([^"]+)"', open(sp, "rb").read(), re.M)
            if m:
                name = m.group(1).decode("latin1").strip()
                sub = name.split(":", 1)[1].strip() if ":" in name else name
            break
    sub = re.sub(r'[<>:"/\|?*]', "", sub).strip() or stem
    m = re.fullmatch(r"cpower(\d)", stem.lower())      # Captain Power : niveau de la cassette
    if m:
        return f"{tit} (Skill {m.group(1)}) {sub}"
    return f"{tit} - {sub}"

def run_convert():
    _enable_ansi()
    os.makedirs(OUT_DIR, exist_ok=True)
    # restes eventuels d'un ancien outil de conversion
    for d in ("temp_frames", "temp_clip"):
        shutil.rmtree(d, ignore_errors=True)
    if os.path.exists("temp_audio.raw"):
        os.remove("temp_audio.raw")
    rep = Report()
    seen, used, videos, oggs = set(), set(), [], []

    def note_unknown(gid, tit, stem):
        if catalog_entry(gid) is None and stem.lower() not in KNOWN:
            rep.unknown.append(tit)

    # 1) framefiles (.txt)
    for r, ds, fs in os.walk("."):
        if any(x in r for x in SKIP_DIRS):
            continue
        for fn in sorted(fs):
            low = fn.lower()
            if low.endswith(VIDEO_EXT):
                videos.append(os.path.join(r, fn))
            elif low.endswith(".ogg"):
                oggs.append(os.path.join(r, fn))
            if not low.endswith(".txt"):
                continue
            p = os.path.join(r, fn)
            missing = []
            cs = parse_ff(p, missing)
            if not cs:
                if missing:
                    gid, tit = identify(p)
                    rep.skipped.append((p, f"framefile found but its video(s) are missing: "
                                           + ", ".join(os.path.basename(m) for m in missing[:6])
                                           + (" ..." if len(missing) > 6 else ""), known_text(gid)))
                continue                       # pas un framefile (readme, etc.)
            for _, vp in cs:
                used.add(os.path.normcase(os.path.abspath(vp)))
            gid, tit = identify(p)
            vids = frozenset(os.path.normcase(os.path.abspath(vp)) for _, vp in cs)
            # jeu en plusieurs parties (Captain Power 1-4/gh, Video Driver...) : chaque partie a ses videos
            # et son script -> "Titre - titre de la partie" (singeSetGameName du script de la partie)
            pt = part_title(r, fn, tit, vids)
            if pt:
                tit = pt
            if tit in seen:
                rep.infos.append((p, f"same title as another game ({tit}): ignored"))
                continue
            seen.add(tit)
            note_unknown(gid, tit, os.path.splitext(fn)[0])
            g = rep.game(tit, gid, f"framefile {p}")
            if not (os.path.exists(_outputs(tit)[0])):
                cs = singe_extra_clips(gid, os.path.splitext(fn)[0], cs, g)
                for _, vp in cs:               # clips ajoutes : pas des "videos sans framefile"
                    used.add(os.path.normcase(os.path.abspath(vp)))
            if missing:
                g["notes"].append("video(s) listed in the framefile but missing (converted without them): "
                                  + ", ".join(os.path.basename(m) for m in missing))
            convert_game(cs, gid, tit, g)
            if g["status"] != "error":
                auto_singe_pack(gid, tit, os.path.splitext(fn)[0], cs, g)

    # 2) videos citees par aucun framefile
    pending = []
    for vp in videos:
        if os.path.normcase(os.path.abspath(vp)) in used:
            continue
        gid, tit = identify(vp)
        vbi = os.path.splitext(vp)[0] + ".vbi"
        has_ogg = os.path.isfile(os.path.splitext(vp)[0] + ".ogg")
        if tit in seen:
            rep.infos.append((vp, f"not used by any framefile, and {tit} is already converted from another source"))
            continue
        if os.path.isfile(vbi):
            seen.add(tit)
            note_unknown(gid, tit, os.path.splitext(os.path.basename(vp))[0])
            g = rep.game(tit, gid, f"video + VBI picture numbers ({os.path.basename(vbi)})")
            convert_game([(0, vp)], gid, tit, g, vbi=vbi, note="picture numbers read from " + os.path.basename(vbi))
        else:
            og, _, oi = _outputs(tit)
            if os.path.exists(og) and os.path.exists(oi):
                seen.add(tit)
                rep.game(tit, gid, "earlier run")["status"] = "already done"
                continue
            pending.append(vp)
            what = "video" + (" + .ogg" if has_ogg else " (no .ogg: no sound)")
            rep.skipped.append((vp, f"{what} present, but NO framefile (.txt) and NO .vbi file: "
                                    "the disc frame numbers are unknown", known_text(gid)))

    # sons sans video
    vids = {os.path.normcase(os.path.splitext(os.path.abspath(v))[0]) for v in videos}
    for op in oggs:
        if os.path.normcase(os.path.splitext(os.path.abspath(op))[0]) not in vids:
            gid, _ = identify(op)
            rep.skipped.append((op, "audio (.ogg) without its video (.m2v) next to it", known_text(gid)))

    # 3) proposition : recherche automatique des framefiles
    if pending:
        _, unused = describe_pending(pending)
        if unused:
            # videos en trop d'un jeu deja converti par son framefile : rien a demander
            print()
            print(f"{BOLD}Note: {len(unused)} video(s) ignored, not used by their game:{RST}")
            ul, _ = describe_pending(unused)
            for line in ul:
                print(line)
            keep = set(unused)
            pending = [v for v in pending if v not in keep]
    if pending:
        print()
        print(f"{BOLD}{len(pending)} video(s) without framefile or .vbi, by game:{RST}")
        for line in describe_pending(pending)[0]:
            print(line)
        print()
        print(RED + BOLD + WARNING_TEXT + RST)
        print()
        print("Alternative: search every framefile (.txt) in this folder, its parent folders,\n"
              "and --search <folder>, and use the one that lists the same video\n"
              "file name; if none is found, assume the video starts at disc frame 0.")
        if ask_yes_no("Try this alternative for these videos?"):
            print("Searching framefiles ...")
            by_video = index_framefiles(search_roots())
            done = set()
            for vp in pending:
                key = os.path.normcase(os.path.abspath(vp))
                if key in done:
                    continue
                gid, tit = identify(vp)
                if tit in seen:
                    continue
                seen.add(tit)
                rep.skipped = [s for s in rep.skipped if s[0] != vp]
                note_unknown(gid, tit, os.path.splitext(os.path.basename(vp))[0])
                found = auto_framefile(vp, by_video)
                if found:
                    ffp, cs, missing = found
                    for _, f in cs:
                        done.add(os.path.normcase(os.path.abspath(f)))
                        rep.skipped = [s for s in rep.skipped
                                       if os.path.normcase(os.path.abspath(s[0])) != os.path.normcase(os.path.abspath(f))]
                    g = rep.game(tit, gid, f"AUTOMATIC framefile (found by file name, NOT verified): {ffp}")
                    g["notes"].append("framefile found automatically: check that scenes match")
                    if missing:
                        g["notes"].append("clips listed in that framefile but missing here: " + ", ".join(missing))
                    convert_game(cs, gid, tit, g, note="AUTO framefile " + ffp)
                    if g["status"] != "error":
                        auto_singe_pack(gid, tit, os.path.splitext(os.path.basename(ffp))[0], cs, g)
                else:
                    g = rep.game(tit, gid, "ASSUMED: single clip starting at disc frame 0 (no framefile found)")
                    g["notes"].append("disc frame numbers are a GUESS (start = 0): fine for watching, "
                                      "probably wrong for playing")
                    convert_game([(0, vp)], gid, tit, g, note="ASSUMED start at disc frame 0")

    print()
    write_report(rep, os.path.abspath("."))

    # verification / reparation des videos deja sur la carte SD (ou dans gwld_output)
    dirs = [OUT_DIR] if os.path.isdir(OUT_DIR) else []
    if os.name == "nt":
        dirs += [f"{c}:\\roms\\laserdisc" for c in "DEFGHIJKLMNOPQRSTUVWXYZ"
                 if os.path.isdir(f"{c}:\\roms\\laserdisc")]
    for d in dirs:
        if any(f.lower().endswith(".gwld") for f in os.listdir(d)):
            print()
            if ask_yes_no(f"Check (and repair if needed) the videos already in {d} ?"):
                run_fix(d)


# ===========================================================================
# Paquet .gwlp
# ===========================================================================
"""
Format .gwlp (petit-boutiste) :
  en-tete (128 octets)
    char  magic[4]      "GWLP"
    u32   version       1
    u32   kind          0 = index seul, 1 = jeu Singe, 2 = jeu a ROM
    u32   n_entries
    u32   dir_offset    position du repertoire
    u32   reserved[3]
    char  id[32]        identifiant (ex. "lair", "Chantze_HD")
    char  script[64]    script de depart (jeux Singe), chemin du paquet
  repertoire : n_entries x 128 octets
    char  path[96]      chemin en minuscules, separateur "/"
    u8    type          1 script Lua, 2 image, 3 police TTF, 4 son ADPCM,
                        5 fichier de donnees (cfg...), 6 index des clips (texte gwli)
    u8    comp          0 brut, 1 LZMA (format du firmware : dict 16 Ko, sans en-tete)
    u16   flags
    u32   offset
    u32   stored_size
    u32   raw_size
    u16   w, h          images : taille annoncee aux scripts (taille d'origine)
    u16   sw, sh        images : taille stockee (reduite si trop grande)
    u32   extra         sons : nombre d'echantillons
    u8    pad[...]
  donnees

Image (type 2), avant compression :
    u16 n_colors | n_colors x (u16 rgb565, u8 alpha) | sw*sh octets d'index
    (l'index 0 est toujours transparent)
Son (type 4) : IMA ADPCM mono 22050 Hz, blocs de 512 octets
    (chaque bloc : i16 predicteur, u8 index, u8 0, puis 1016 echantillons sur 4 bits)
"""
OVL_W, OVL_H = 360, 240          # overlay du mode "Minimal" des jeux Singe 2
MAX_SPR_W, MAX_SPR_H = 320, 240  # au-dela, l'image est reduite pour la console
SR = 22050

TYPE_SCRIPT, TYPE_IMAGE, TYPE_FONT, TYPE_SOUND, TYPE_DATA, TYPE_INDEX = 1, 2, 3, 4, 5, 6
KIND_INDEX, KIND_SINGE, KIND_ROM = 0, 1, 2


def lzma_fw(data):
    """Compression compatible avec lzma_inflate() du firmware."""
    c = lzma.compress(data, format=lzma.FORMAT_ALONE,
                      filters=[{"id": lzma.FILTER_LZMA1, "preset": 9 | lzma.PRESET_EXTREME,
                                "dict_size": 16 * 1024, "lc": 3, "lp": 0, "pb": 2}])
    return c[13:]


# ---------------------------------------------------------------- PNG -------
def png_decode(path):
    """Decodeur PNG minimal (Python pur). Retourne (w, h, pixels RGBA bytes)."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("pas un PNG")
    pos, idat, plte, trns = 8, [], None, None
    while pos < len(data):
        ln, typ = struct.unpack(">I4s", data[pos:pos + 8])
        chunk = data[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if typ == b"IHDR":
            w, h, depth, ctype, _, _, inter = struct.unpack(">IIBBBBB", chunk)
        elif typ == b"PLTE":
            plte = chunk
        elif typ == b"tRNS":
            trns = chunk
        elif typ == b"IDAT":
            idat.append(chunk)
        elif typ == b"IEND":
            break
    chans = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    bpp_bits = chans * depth
    bpp = max(1, bpp_bits // 8)
    raw = zlib.decompress(b"".join(idat))
    passes = ([(0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4), (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)]
              if inter else [(0, 0, 1, 1)])

    def sample(row, x, c):          # valeur 8 bits d'un canal
        if depth == 8:
            return row[x * chans + c]
        if depth == 16:
            return row[(x * chans + c) * 2]
        bit = (x * chans + c) * depth
        v = (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1)
        return v if ctype == 3 else v * 255 // ((1 << depth) - 1)

    rgba = bytearray(w * h * 4)
    p = 0
    for x0, y0, dx, dy in passes:
        pw = (w - x0 + dx - 1) // dx
        ph = (h - y0 + dy - 1) // dy
        if pw <= 0 or ph <= 0:
            continue
        stride = (pw * bpp_bits + 7) // 8
        prev = bytearray(stride)
        for py in range(ph):
            f = raw[p]; p += 1
            line = bytearray(raw[p:p + stride]); p += stride
            if f == 1:
                for i in range(bpp, stride): line[i] = (line[i] + line[i - bpp]) & 255
            elif f == 2:
                for i in range(stride): line[i] = (line[i] + prev[i]) & 255
            elif f == 3:
                for i in range(stride):
                    a = line[i - bpp] if i >= bpp else 0
                    line[i] = (line[i] + ((a + prev[i]) >> 1)) & 255
            elif f == 4:
                for i in range(stride):
                    a = line[i - bpp] if i >= bpp else 0
                    b = prev[i]; c = prev[i - bpp] if i >= bpp else 0
                    pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                    pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                    line[i] = (line[i] + pr) & 255
            prev = line
            y = y0 + py * dy
            for px in range(pw):
                x = x0 + px * dx
                if ctype == 3:
                    i = sample(line, px, 0)
                    r, g, b = plte[i * 3:i * 3 + 3]
                    a = trns[i] if trns and i < len(trns) else 255
                elif ctype == 0:
                    r = g = b = sample(line, px, 0); a = 255
                elif ctype == 4:
                    r = g = b = sample(line, px, 0); a = sample(line, px, 1)
                elif ctype == 2:
                    r, g, b = (sample(line, px, c) for c in range(3)); a = 255
                else:
                    r, g, b, a = (sample(line, px, c) for c in range(4))
                o = (y * w + x) * 4
                rgba[o:o + 4] = bytes((r, g, b, a))
    return w, h, bytes(rgba)


def downscale(w, h, rgba, nw, nh):
    out = bytearray(nw * nh * 4)
    for y in range(nh):
        sy = y * h // nh
        for x in range(nw):
            sx = x * w // nw
            o, s = (y * nw + x) * 4, (sy * w + sx) * 4
            out[o:o + 4] = rgba[s:s + 4]
    return bytes(out)


def encode_blank():
    """Image 1x1 transparente (meme format que encode_image)."""
    import tempfile
    tmp = os.path.join(tempfile.gettempdir(), "gwld_blank.png")
    if not os.path.isfile(tmp):
        import zlib as _z
        def chunk(tag, data):
            c = struct.pack(">I", len(data)) + tag + data
            return c + struct.pack(">I", _z.crc32(tag + data) & 0xFFFFFFFF)
        png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)) + \
              chunk(b"IDAT", _z.compress(b"\x00\x00\x00\x00\x00")) + chunk(b"IEND", b"")
        open(tmp, "wb").write(png)
    return encode_image(tmp)


def encode_image(path, scale_x=1.0, pre_scale=1.0):
    w, h, rgba = png_decode(path)
    if os.path.basename(path).lower() == "scanlines.png":
        # effet de lignes d'ecran cathodique : inutile sur la console et tres lourd en memoire
        return encode_blank()
    if pre_scale != 1.0:
        # images "Lores" (Time Gal, Hayate) ramenees a la taille des images "Minimal" que le
        # Framework attend dans ce mode : 1,5 fois plus petites, et autant de memoire en moins
        nw, nh = max(1, round(w * pre_scale)), max(1, round(h * pre_scale))
        rgba = downscale(w, h, rgba, nw, nh)
        w, h = nw, nh
    sw, sh = w, h
    # l'overlay du jeu (360 de large) est affiche sur 320 pixels : on reduit
    # l'image horizontalement d'autant, et aussi si elle depasse l'ecran
    sw = max(1, round(w * scale_x))
    if sw > MAX_SPR_W or sh > MAX_SPR_H:
        k = min(MAX_SPR_W / sw, MAX_SPR_H / sh)
        sw, sh = max(1, int(sw * k)), max(1, int(sh * k))
    if (sw, sh) != (w, h):
        rgba = downscale(w, h, rgba, sw, sh)
    # palette : index 0 = transparent ; couleurs RGB565 + alpha
    def keys(shift_c, shift_a):
        ks = []
        for i in range(0, len(rgba), 4):
            r, g, b, a = rgba[i:i + 4]
            if a < 8:
                ks.append(None)
            else:
                ks.append((r >> shift_c << shift_c, g >> shift_c << shift_c,
                           b >> shift_c << shift_c, min(255, (a >> shift_a << shift_a) + (1 << shift_a) - 1)
                           if shift_a else a))
        return ks
    for sc, sa in ((0, 0), (3, 4), (4, 5), (4, 6), (5, 6), (5, 7)):
        ks = keys(sc, sa)
        uniq = sorted(set(k for k in ks if k is not None))
        if len(uniq) <= 255:
            break
    else:
        # dernier recours : les 255 couleurs les plus frequentes
        from collections import Counter
        cnt = Counter(k for k in ks if k is not None)
        uniq = [k for k, _ in cnt.most_common(255)]
    index = {k: i + 1 for i, k in enumerate(uniq)}
    def nearest(k):
        best, bd = 1, 1 << 30
        for kk, i in index.items():
            d = sum((a - b) ** 2 for a, b in zip(k, kk))
            if d < bd: best, bd = i, d
        index[k] = best
        return best
    pix = bytes(0 if k is None else (index.get(k) or nearest(k)) for k in ks)
    pal = bytearray(struct.pack("<H", len(uniq) + 1))
    pal += struct.pack("<HB", 0, 0)
    for r, g, b, a in uniq:
        pal += struct.pack("<HB", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3), a)
    return bytes(pal) + pix, (w, h, sw, sh)


# ---------------------------------------------------------------- son -------
_STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
         73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
         449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
         2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
         9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
_IDX = [-1, -1, -1, -1, 2, 4, 6, 8]
BLOCK = 512
SPB = 1 + (BLOCK - 4) * 2       # echantillons par bloc (1017)


def adpcm_encode(pcm):
    """IMA ADPCM mono, blocs de 512 octets (en-tete : 1er echantillon + index)."""
    out = bytearray()
    n = len(pcm)
    pred, idx = 0, 0
    for start in range(0, n, SPB):
        blk = pcm[start:start + SPB]
        blk += [0] * (SPB - len(blk))
        pred = blk[0]
        out += struct.pack("<hBB", pred, idx, 0)
        nib = []
        for s in blk[1:]:
            step = _STEP[idx]
            diff = s - pred
            code = 0
            if diff < 0:
                code = 8; diff = -diff
            delta = step >> 3
            if diff >= step: code |= 4; diff -= step; delta += step
            step >>= 1
            if diff >= step: code |= 2; diff -= step; delta += step
            step >>= 1
            if diff >= step: code |= 1; delta += step
            pred = pred - delta if code & 8 else pred + delta
            pred = max(-32768, min(32767, pred))
            idx = max(0, min(88, idx + _IDX[code & 7]))
            nib.append(code)
        for i in range(0, len(nib), 2):
            out.append(nib[i] | (nib[i + 1] << 4 if i + 1 < len(nib) else 0))
    return bytes(out)


def encode_sound(path):
    r = subprocess.run(("ffmpeg", "-v", "error", "-i", path, "-f", "s16le", "-acodec", "pcm_s16le",
                        "-ac", "1", "-ar", str(SR), "-"), capture_output=True)
    if r.returncode != 0:
        raise ValueError("ffmpeg n'a pas pu lire le son")
    pcm = list(struct.unpack(f"<{len(r.stdout) // 2}h", r.stdout[:len(r.stdout) // 2 * 2]))
    return adpcm_encode(pcm), len(pcm)


# ---------------------------------------------------------------- paquet ----
class Pack:
    def __init__(self, gid, kind, script=""):
        self.gid, self.kind, self.script = gid, kind, script
        self.entries = []          # (path, type, comp, raw_size, w, h, sw, sh, extra, blob)

    def add(self, path, typ, raw, comp=True, w=0, h=0, sw=0, sh=0, extra=0):
        path = path.replace("\\", "/").lower()
        if len(path.encode()) > 95:
            raise ValueError(f"chemin trop long : {path}")
        blob = lzma_fw(raw) if comp and raw else raw
        if comp and len(blob) >= len(raw):
            blob, comp = raw, False
        self.entries.append((path, typ, 1 if comp else 0, len(raw), w, h, sw, sh, extra, blob))

    def write(self, out_path):
        n = len(self.entries)
        dir_off = 128
        data_off = dir_off + n * 128
        directory, blobs, pos = bytearray(), bytearray(), data_off
        seen = {}                  # contenus identiques (ex. score.ttf = default.ttf) : stockes une fois
        for path, typ, comp, raw_size, w, h, sw, sh, extra, blob in self.entries:
            key = (typ, comp, raw_size, hashlib.md5(blob).digest())
            at = seen.get(key)
            if at is None:
                at = seen[key] = pos
                blobs += blob
                pos += len(blob)
            directory += struct.pack("<96sBBHIIIHHHHI", path.encode(), typ, comp, 0, at, len(blob),
                                     raw_size, w, h, sw, sh, extra).ljust(128, b"\0")
        hdr = struct.pack("<4sIIII12s32s64s", b"GWLP", 1, self.kind, n, dir_off, b"",
                          self.gid.encode()[:31], self.script.encode()[:63])
        with open(out_path, "wb") as f:
            f.write(hdr); f.write(directory); f.write(blobs)
        return pos


# ---------------------------------------------------------- jeux Singe -------
SCRIPT_EXT = (".singe", ".lua")
DATA_EXT = (".cfg", ".txt", ".dat", ".ini", ".ram")   # .ram : captainpower.ram (fichier chiffre lu par Captain Power)


# Fichiers chiffres par le module md5 d'Hypseus (md5.crypt) et affiches par spriteLoadData : la console n'a
# pas de decodeur PNG -> l'image est dechiffree ici et rangee convertie sous "__sld/<md5 du clair>.png".
MD5_KEYS = [bytes.fromhex("247359756736773747257773613234656b4c55212171647a47794b513835")]   # Captain Power (Widge)


def md5_decrypt(c, key):
    ls = c[0] if c else 255
    if not c or ls > 16 or len(c) < ls + 1:
        return None
    block = bytearray(16)
    block[:ls] = c[1:1 + ls]
    out, i, data = bytearray(), 0, c[1 + ls:]
    while i < len(data):
        code = bytearray(hashlib.md5(bytes(block) + key).digest())
        chunk = data[i:i + 16]
        for j in range(len(chunk)):
            code[j] ^= chunk[j]
        out += code[:len(chunk)]
        block[:len(chunk)] = chunk
        i += 16
    return bytes(out)


def sld_image(pk, data, log=print):
    import tempfile
    for key in MD5_KEYS:
        d = md5_decrypt(data, key)
        if d and d[:8] == b"\x89PNG\r\n\x1a\n":
            with tempfile.TemporaryDirectory() as td:
                tp = os.path.join(td, "sld.png")
                open(tp, "wb").write(d)
                raw, (w, h, sw, sh) = encode_image(tp)
            pk.add("__sld/" + hashlib.md5(d).hexdigest() + ".png", TYPE_IMAGE, raw, w=w, h=h, sw=sw, sh=sh)
            log(f"  image dechiffree (spriteLoadData) {w}x{h}")
            return True
    return False


LUAC_GW = os.path.join(os.path.dirname(os.path.abspath(__file__)), "luac_gw.exe")


def compile_lua(txt, vpath, log=print):
    """Compile un script en bytecode de la console avec luac_gw.exe (Lua du core, float,
    32 bits). Les gros scripts ne se compilent pas dans le tas de la console (~500 Ko).
    Sans luac_gw.exe, ou en cas d'erreur, le source est garde (compile sur la console)."""
    if not os.path.isfile(LUAC_GW) or txt[:1] == b"\x1b":
        return txt
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        src, dst = os.path.join(td, "s.lua"), os.path.join(td, "s.luac")
        open(src, "wb").write(txt)
        r = subprocess.run([LUAC_GW, src, dst, "@" + vpath.lower()], capture_output=True, text=True)
        if r.returncode != 0 or not os.path.isfile(dst):
            log(f"  {vpath} : compilation PC impossible ({r.stderr.strip()}), source garde")
            return txt
        return open(dst, "rb").read()


def lazy_hitbox_map(game_dir):
    """Jeux au pistolet (American Laser Games) : les fichiers hitbox-*/hitmap-* ne
    contiennent que des fonctions GetXxxArray() appelees au debut d'un niveau, mais le
    script les charge tous au demarrage (plusieurs centaines de Ko de bytecode : trop pour
    le tas Lua de la console). Retourne {nom de fichier: [fonctions]} pour ceux qu'on peut
    charger a la demande (fichier fait uniquement de definitions de fonctions)."""
    out = {}
    for fn in sorted(os.listdir(game_dir)):
        low = fn.lower()
        if not (re.match(r"(\w+-)?hit(box|map)", low) and low.endswith(".singe")):   # hitbox-x, platoon-hitbox-x
            continue
        src = open(os.path.join(game_dir, fn), "rb").read().decode("latin1")
        names = lua_toplevel_functions(src)
        if names:
            out[fn] = names
    return out


_LUA_TOK = re.compile(r"""--\[(=*)\[.*?\]\1\]|--[^\n]*|\[(=*)\[.*?\]\2\]|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'"""
                      r"""|[A-Za-z_]\w*|\d+\.?\d*(?:[eE][+-]?\d+)?|\S""", re.S)


def lua_function_texts(src):
    """{nom: texte} des fonctions globales de premier niveau d'un fichier."""
    toks = [(m.group(0), m.start(), m.end()) for m in _LUA_TOK.finditer(src) if not m.group(0).startswith("--")]
    out, depth, start, name = {}, 0, None, None
    for i, (t, a, b) in enumerate(toks):
        if t in ("function", "do", "then", "repeat"):
            if depth == 0 and t == "function" and i + 1 < len(toks):
                start, name = a, toks[i + 1][0]
            depth += 1
        elif t in ("end", "until"):
            depth -= 1
            if depth == 0 and start is not None:
                out[name] = src[start:b]
                start = None
        elif t == "elseif":
            depth -= 1
    return out


def lua_toplevel_functions(src):
    """Noms des fonctions globales si le fichier ne contient QUE des
    'function Nom(...) ... end' au premier niveau ; sinon None."""
    depth, names, state = 0, [], 0      # state 0 : attend 'function' ; 1 : nom ; 2 : '(' ; 3 : params
    for m in _LUA_TOK.finditer(src):
        t = m.group(0)
        if t.startswith("--"):
            continue
        if depth == 0:
            if state == 0:
                if t != "function": return None
                state = 1
            elif state == 1:
                if not re.match(r"[A-Za-z_]\w*$", t): return None
                names.append(t); state = 2
            elif state == 2:
                if t != "(": return None
                state = 3
            elif state == 3:
                if t == ")": depth, state = 1, 0
            continue
        if t in ("function", "do", "then", "repeat"):
            depth += 1
        elif t in ("end", "until"):
            depth -= 1
        elif t == "elseif":
            depth -= 1                  # son 'then' rouvrira le bloc
    return names if depth == 0 and state == 0 and names else None


def _lua_str(b):
    """Litteral Lua pour des octets quelconques (\\ddd sur 3 chiffres)."""
    return '"' + "".join(chr(c) if (48 <= c <= 57 or 65 <= c <= 90 or 97 <= c <= 122) else f"\\{c:03d}" for c in b) + '"'


def _box_blob(rows, compact=False):
    """rows {index: [valeurs]} -> donnees __gwbox (voir singe.c) ou None si hors format.
    Format : n (16 bits), w (8 bits), es (taille 2/4 ; 0x10 = 16 bits sans signe ; 0x20 = motif),
    [p (16 bits)], p longueurs (255 = ligne absente), puis p*w nombres entiers.
    compact : motif repete (ligne i = ligne (i-1) mod p + 1), colonnes nulles de fin non
    stockees (lues comme 0), 16 bits sans signe pour 32768-65535 (numeros d'image)."""
    n = max(rows) if rows else 0
    if rows and (min(rows) < 1 or n > 65535):
        return None
    w = max((len(v) for v in rows.values()), default=0)
    if w > 253:
        return None
    for r in rows.values():
        if any(v != int(v) for v in r):
            return None
    p = n
    if compact and n > 1:
        key = [tuple(rows[i]) if i in rows else None for i in range(1, n + 1)]
        for cand in range(1, n // 2 + 1):
            if n % cand == 0 and all(key[i] == key[i - cand] for i in range(cand, n)):
                p = cand
                break
        nz = [k for r in rows.values() for k, v in enumerate(r) if v]
        w = max(nz) + 1 if nz else 0
    vals = []
    for i in range(1, p + 1):
        r = rows.get(i, [])
        for k in range(w):
            vals.append(int(r[k]) if k < len(r) else 0)
    flags = 0
    if all(-32768 <= v <= 32767 for v in vals):
        es = 2
    elif compact and all(0 <= v <= 65535 for v in vals):
        es, flags = 2, 0x10
    elif all(-2**31 <= v < 2**31 for v in vals):
        es = 4
    else:
        return None
    if p != n:
        flags |= 0x20
    lens = bytes(len(rows[i]) if i in rows else 255 for i in range(1, p + 1))
    hdr = struct.pack("<HBB", n, w, es | flags) + (struct.pack("<H", p) if p != n else b"")
    fmt = "h" if es == 2 and not flags & 0x10 else "H" if es == 2 else "i"
    return hdr + lens + struct.pack(f"<{len(vals)}{fmt}", *vals)


_BOX_FAIL = []
_IDENT = re.compile(r"[A-Za-z_]\w*$")
_NUMTOK = re.compile(r"\d+\.?\d*(?:[eE][+-]?\d+)?$")
_KEYWORDS = {"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "if", "in",
             "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"}


class _BoxFail(Exception):
    pass


_ELEM_W = {}

_RECAL = re.compile(
    rb"for\s+i\s*=\s*1\s*,\s*#(?P<t>\w+)\s+do\s+"
    rb"(?P=t)\[i\]\[1\]\s*=\s*math\.floor\(\s*(?P=t)\[i\]\[1\]\s*-\s*3\.6\s*\+\s*\(?\s*(?P=t)\[i\]\[1\]\s*\)?\s*/\s*50\s*\)?\s*\)\s+"
    rb"(?P=t)\[i\]\[3\]\s*=\s*math\.ceil\(\s*(?P=t)\[i\]\[3\]\s*-\s*3\.6\s*\+\s*\(?\s*(?P=t)\[i\]\[1\]\s*\)?\s*/\s*50\s*\)?\s*\)\s+"
    rb"if\s*\(\s*(?P=t)\[i\]\[1\]\s*<=\s*0\s*\)\s*then\s+(?P=t)\[i\]\[1\]\s*=\s*1\s+end\s+"
    rb"if\s*\(\s*(?P=t)\[i\]\[2\]\s*<=\s*0\s*\)\s*then\s+(?P=t)\[i\]\[2\]\s*=\s*1\s+end\s+"
    rb"if\s*\(\s*(?P=t)\[i\]\[3\]\s*>=\s*360\s*\)\s*then\s+(?P=t)\[i\]\[3\]\s*=\s*359\s+end\s+"
    rb"if\s*\(\s*(?P=t)\[i\]\[4\]\s*>=\s*240\s*\)\s*then\s+(?P=t)\[i\]\[4\]\s*=\s*239\s+end\s+"
    rb"end\b")


def spacepirates_title_fix(txt):
    """Space Pirates (portage MP / HD) : passer l'intro (A) ou la fin de la demo fige l'image offsetMenus 3 s,
    qui est "CONTINUE? 9" dans la video. On montre a la place le logo SPACE PIRATES (image 1214, que l'intro
    saute) pendant 1 s."""
    low = txt.lower()
    if b"spacepirates" not in low and b"space_pirates" not in low:   # Mad Dog II a le meme code : pas touche
        return txt
    return re.sub(rb"discSkipToFrame\(offsetMenus\)(\s*)discPause\(\)(\s*)timerON\(3\)",
                  rb"discSkipToFrame(1214)\1discPause()\2timerON(1)", txt)


def choice_skip_fix(txt):
    """Space Battleship Yamato (Singe 1) : sur l'ecran de choix du niveau (4 cases au viseur), checkSkip renvoie
    "reussi" pour n'importe quelle touche (et passe la scene). Sur la console la croix deplace le viseur : le 1er
    mouvement validait le choix (scene passee, ou attente de la fin avec bip a chaque A). Sur cet ecran les
    directions sont ignorees (MOVEPENDING) et seul le bouton 1 (A) valide."""
    old = b"function checkSkip(playerMove, curMove)"
    if old not in txt or b"choiceLevel" not in txt:
        return txt
    new = (old + b"\n\tif choiceMode == true and iCurPos == choiceLevel and playerMove ~= BUTTON1 and myButton ~= 8 then"
           b" return MOVEPENDING end")
    return txt.replace(old, new, 1)


def recal_loops(txt):
    """Boucle de recalage des zones de tir des versions MP (setupLevel, ~220 ms en Lua par niveau) :
    faite en C par __gwrecal (singe.c) quand le tableau est un __gwbox complet ; sinon la boucle
    d'origine s'execute (secours)."""
    return _RECAL.sub(lambda m: b"if not (__gwrecal and __gwrecal(" + m.group("t") + b")) then "
                      + m.group(0) + b" end", txt)


def _elem_written(game_dir):
    """Tableaux dont les scripts du jeu (hors fichiers de zones) modifient des cases une par une
    (nom[i][j] = v) : gardes au format complet, les autres passent au format compact."""
    if game_dir not in _ELEM_W:
        w = set()
        for r, _, fs in os.walk(game_dir):
            for fn in fs:
                if fn.lower().endswith(SCRIPT_EXT) and not re.match(r"(\w+-)?hit(box|map)", fn.lower()):
                    t = open(os.path.join(r, fn), "rb").read().decode("latin1")
                    t = re.sub(r"--[^\n]*", "", t)
                    for m in re.finditer(r"\b(\w+)\s*\[[^\]\n]*\]\s*\[[^\]\n]*\]\s*=(?!=)", t):
                        w.add(m.group(1).lower())
        _ELEM_W[game_dir] = w
    return _ELEM_W[game_dir]


def compact_hitbox_functions(txt, blobs=None, prefix="", full=None):
    """Jeux au pistolet : une fonction faite uniquement de 'nom[i] = {x1, y1, x2, y2}'
    (et nom = nil / nom = {} / nom[i][j] = {...}, boucles for numeriques, 'local i',
    affectations simples nom = autre) est remplacee par nom = __gwbox("...") : meme contenu,
    2 ou 4 octets par nombre au lieu d'une table Lua par ligne (voir singe.c).
    Toute autre instruction laisse la fonction telle quelle."""
    src = txt.decode("latin1")
    toks = [(m.group(0), m.start(), m.end()) for m in _LUA_TOK.finditer(src) if not m.group(0).startswith("--")]
    T = [t[0] for t in toks]
    N = len(T)

    def expr(k, env, stops):
        if k + 1 < N and T[k + 1] in stops and _NUMTOK.match(T[k]):
            return float(T[k]), k + 1               # cas courant : un seul nombre
        s = ""
        while k < N and T[k] not in stops:
            t = T[k]
            if _NUMTOK.match(t) or t in ("+", "-", "*", "/", "(", ")"):
                s += t
            elif t in env:
                s += repr(env[t])
            else:
                raise _BoxFail(k)
            k += 1
        try:
            return float(eval(s, {"__builtins__": {}})), k
        except Exception:
            raise _BoxFail(k)

    def block(k, env, st, order, alias):
        """execute les instructions jusqu'au 'end' (non consomme) ; rend k"""
        while k < N and T[k] != "end":
            t = T[k]
            if t == ";":
                k += 1; continue
            if t == "local" and k + 1 < N and _IDENT.match(T[k + 1]) and T[k + 2] != "=":
                k += 2; continue
            if t == "for" and _IDENT.match(T[k + 1]) and T[k + 2] == "=":
                var = T[k + 1]
                a, k2 = expr(k + 3, env, (",",))
                b, k2 = expr(k2 + 1, env, (",", "do"))
                step = 1.0
                if T[k2] == ",":
                    step, k2 = expr(k2 + 1, env, ("do",))
                if T[k2] != "do" or step == 0:
                    raise _BoxFail(k2)
                body, end_k, v, guard = k2 + 1, None, a, 0
                while (v <= b) if step > 0 else (v >= b):
                    end_k = block(body, dict(env, **{var: v}), st, order, alias)
                    v += step; guard += 1
                    if guard > 100000:
                        raise _BoxFail(k)
                if end_k is None:                     # boucle vide : trouve le 'end'
                    end_k = block(body, dict(env, **{var: a}), {}, [], [])
                k = end_k + 1
                continue
            if t == "return" and _IDENT.match(T[k + 1]):
                raise _BoxFail(k)                     # rare : non gere
            if not _IDENT.match(t) or t in _KEYWORDS:
                raise _BoxFail(k)
            name = t; k += 1
            idx = []
            while T[k] == "[":
                v, k = expr(k + 1, env, ("]",))
                if v != int(v):
                    raise _BoxFail(k)
                idx.append(int(v)); k += 1
            if len(idx) > 2 or T[k] != "=":
                raise _BoxFail(k)
            k += 1
            if not idx and T[k] != "{" and k + 1 < N and T[k + 1] not in ("[", ".", "(", ":"):
                if T[k] == "nil":
                    if name not in st: order.append(name)
                    st[name] = None
                else:                                 # nom = autre / nombre / chaine : recopie
                    alias.append(f"{name} = {T[k]}")
                    alias_targets.add(name)
                k += 1; continue
            if _IDENT.match(T[k]) and T[k + 1] == "[" and idx and T[k] in st and st[T[k]]:
                # nom[i] = autre[j] : recopie de la ligne (valeurs)
                src_name = T[k]
                v, k = expr(k + 2, env, ("]",))
                k += 1
                if v != int(v) or int(v) not in st[src_name]["d1"]:
                    raise _BoxFail(k)
                vals = list(st[src_name]["d1"][int(v)])
            else:
                if T[k] != "{":
                    raise _BoxFail(k)
                k += 1
                vals = []
                while T[k] != "}":
                    v, k = expr(k, env, (",", "}"))
                    vals.append(v)
                    if T[k] == ",":
                        k += 1
                k += 1
            if name not in st:
                order.append(name)
            cur = st.get(name)
            if not idx:
                if vals:
                    raise _BoxFail(k)
                st[name] = {"d1": {}, "d2": {}}
            elif cur is None:
                raise _BoxFail(k)
            elif len(idx) == 1:
                cur["d1"][idx[0]] = vals
                if vals:
                    cur["d2"].pop(idx[0], None)
                else:
                    cur["d2"][idx[0]] = {}            # ligne vide, ou future sous-table nom[i][j]
            else:
                sub = cur["d2"].get(idx[0])
                if sub is None:
                    raise _BoxFail(k)
                sub[idx[1]] = vals
                cur["d1"].pop(idx[0], None)
        return k

    def box_call(blob):
        if blobs is None:
            return f"__gwbox({_lua_str(blob)})"
        path = f"{prefix}{len(blobs)}.bin"
        blobs.append((path, blob))
        return f'__gwboxf("{path}")'

    out, last, i = [], 0, 0
    while i < N:
        if T[i] != "function" or i + 2 >= N or T[i + 2] != "(":
            i += 1; continue
        j = i + 3
        while j < N and T[j] != ")":
            j += 1
        body0 = j + 1
        st, order, alias = {}, [], []
        alias_targets = set()
        try:
            k = block(body0, {}, st, order, alias)
            if k >= N or not order or alias_targets & set(st):
                raise _BoxFail(k)
            # avec blobs : donnees dans des entrees du paquet (__gwboxf), les anciennes
            # zones sont lachees d'abord pour ne jamais avoir deux niveaux en memoire
            code = [f"{name} = nil" for name in order] if blobs is not None else []
            for name in order:
                s = st[name]
                if s is None:
                    code.append(f"{name} = nil"); continue
                if any(s["d2"].values()):
                    if any(v for v in s["d1"].values()):
                        raise _BoxFail(k)
                    code.append(f"{name} = {{}}")
                    for a in sorted(s["d2"]):
                        blob = _box_blob(s["d2"][a], full is not None and name.lower() not in full)
                        if blob is None: raise _BoxFail(k)
                        code.append(f"{name}[{a}] = {box_call(blob)}")
                else:
                    blob = _box_blob(s["d1"], full is not None and name.lower() not in full)
                    if blob is None: raise _BoxFail(k)
                    code.append(f"{name} = {box_call(blob)}")
            code += alias
        except _BoxFail as e:
            kk = e.args[0] if e.args else body0
            kk = min(max(kk, 0), N - 1)
            _BOX_FAIL.append(src[toks[max(kk - 6, 0)][1]:toks[min(kk + 6, N - 1)][2]])
            i = body0; continue
        except IndexError:
            i = body0; continue
        out.append(src[last:toks[body0 - 1][2]])
        out.append("\n" + "\n".join(code) + "\n")
        last = toks[k][1]                             # garde le 'end'
        i = k + 1
    out.append(src[last:])
    return "".join(out).encode("latin1")


# polices OTF dont le jeu n'affiche que quelques caracteres (verifie dans ses scripts)
FONT_CHARS = {
    "riooroitalic.otf": " SHARPSHOOTER0123456789",          # Last Bounty Hunter : "SHARPSHOOTER " .. n
    "glacialindifference.otf": " 0123456789",               # Last Bounty Hunter : chiffres du score
}


def subset_font(data, chars=range(32, 97), upper_alias=True):
    """Police OpenType (CFF, 'OTTO') reduite avec fontTools (si installe) : caracteres 32-96
    (majuscules, chiffres, ponctuation ; Last Bounty Hunter n'ecrit qu'en majuscules avec ses
    3 polices OTF), minuscules dirigees vers les majuscules, sans mise en page ni hinting.
    stb_truetype lit le CFF. Rend l'original en cas de probleme."""
    try:
        import io
        from fontTools import subset
        from fontTools.ttLib import TTFont
        f = TTFont(io.BytesIO(data))
        opt = subset.Options()
        opt.layout_features = []
        opt.hinting = False
        opt.desubroutinize = False
        opt.name_IDs = [1, 2]
        opt.notdef_outline = True
        opt.drop_tables += ["GPOS", "GSUB", "GDEF", "BASE", "JSTF", "DSIG", "kern", "FFTM"]
        sb = subset.Subsetter(opt)
        sb.populate(unicodes=list(chars))
        sb.subset(f)
        if upper_alias:
            for t in f["cmap"].tables:
                if t.isUnicode():
                    for c in range(ord("a"), ord("z") + 1):
                        if c not in t.cmap and c - 32 in t.cmap:
                            t.cmap[c] = t.cmap[c - 32]
        out = io.BytesIO(); f.save(out)
        b = out.getvalue()
        return b if len(b) < len(data) else data
    except Exception:
        return data


def strip_ttf(data, chars=range(32, 256)):
    """Allege une police TrueType pour la console (tas ~500 Ko) : ne garde que les tables
    lues par stb_truetype (cmap glyf head hhea hmtx loca maxp) et, dans glyf, les seuls
    glyphes des caractères 32-255 (+ leurs composants). Le crenage (kern), les noms et
    le hinting disparaissent. En cas de format inattendu, rend la police d'origine."""
    try:
        n = struct.unpack(">H", data[4:6])[0]
        tabs = {}
        for i in range(n):
            tag, _, off, ln = struct.unpack(">4sIII", data[12 + 16 * i:28 + 16 * i])
            tabs[tag] = data[off:off + ln]
        need = (b"cmap", b"glyf", b"head", b"hhea", b"hmtx", b"loca", b"maxp")
        if not all(t in tabs for t in need):
            return data
        head = bytearray(tabs[b"head"])
        nglyph = struct.unpack(">H", tabs[b"maxp"][4:6])[0]
        lfmt = struct.unpack(">h", head[50:52])[0]
        loca = tabs[b"loca"]
        if lfmt == 0:
            lo = [2 * v for v in struct.unpack(f">{nglyph + 1}H", loca[:2 * (nglyph + 1)])]
        else:
            lo = list(struct.unpack(f">{nglyph + 1}I", loca[:4 * (nglyph + 1)]))
        glyf = tabs[b"glyf"]
        # cmap : sous-table format 4 (Unicode BMP)
        cm = tabs[b"cmap"]
        sub = None
        for i in range(struct.unpack(">H", cm[2:4])[0]):
            pid, eid, off = struct.unpack(">HHI", cm[4 + 8 * i:12 + 8 * i])
            if struct.unpack(">H", cm[off:off + 2])[0] == 4 and (pid == 0 or (pid == 3 and eid in (0, 1))):
                sub = off; break
        if sub is None:
            return data
        seg = struct.unpack(">H", cm[sub + 6:sub + 8])[0] // 2
        p = sub + 14
        ends = struct.unpack(f">{seg}H", cm[p:p + 2 * seg]); p += 2 * seg + 2
        starts = struct.unpack(f">{seg}H", cm[p:p + 2 * seg]); p += 2 * seg
        deltas = struct.unpack(f">{seg}h", cm[p:p + 2 * seg]); p += 2 * seg
        ro_pos = p
        ros = struct.unpack(f">{seg}H", cm[p:p + 2 * seg])
        keep = {0}
        for c in chars:
            for s in range(seg):
                if starts[s] <= c <= ends[s]:
                    if ros[s] == 0:
                        g = (c + deltas[s]) & 0xFFFF
                    else:
                        a = ro_pos + 2 * s + ros[s] + 2 * (c - starts[s])
                        g = struct.unpack(">H", cm[a:a + 2])[0]
                        g = (g + deltas[s]) & 0xFFFF if g else 0
                    if 0 < g < nglyph:
                        keep.add(g)
                    break
        todo = list(keep)                         # composants des glyphes composes
        while todo:
            g = todo.pop()
            gd = glyf[lo[g]:lo[g + 1]]
            if len(gd) >= 10 and struct.unpack(">h", gd[:2])[0] < 0:
                q = 10
                while True:
                    fl, gi = struct.unpack(">HH", gd[q:q + 4]); q += 4
                    q += 4 if fl & 1 else 2
                    q += 2 if fl & 8 else 4 if fl & 0x40 else 8 if fl & 0x80 else 0
                    if gi < nglyph and gi not in keep:
                        keep.add(gi); todo.append(gi)
                    if not fl & 0x20:
                        break
        ng, nl = bytearray(), []
        for g in range(nglyph):
            nl.append(len(ng))
            if g in keep:
                ng += glyf[lo[g]:lo[g + 1]]
                ng += b"\0" * (-len(ng) % 4)
        nl.append(len(ng))
        head[50:52] = struct.pack(">h", 1)
        out_tabs = {b"cmap": cm, b"glyf": bytes(ng), b"head": bytes(head), b"hhea": tabs[b"hhea"],
                    b"hmtx": tabs[b"hmtx"], b"loca": struct.pack(f">{len(nl)}I", *nl), b"maxp": tabs[b"maxp"]}
        tags = sorted(out_tabs)
        off = 12 + 16 * len(tags)
        dirs, body = b"", b""
        for t in tags:
            d = out_tabs[t]
            dirs += struct.pack(">4sIII", t, 0, off + len(body), len(d))
            body += d + b"\0" * (-len(d) % 4)
        res = data[:4] + struct.pack(">HHHH", len(tags), 64, 3, len(tags) * 16 - 64) + dirs + body
        return res if len(res) < len(data) else data
    except Exception:
        return data


SPLIT_FUNC = re.compile(r"doLevel\w*$")


def split_level_functions(txt, rare=None, base=""):
    """Jeux au pistolet : sort du script les fonctions globales doLevelXxx (une par niveau,
    ~la moitie du script principal, appelees a chaque image pendant leur niveau) et ne
    charge plus au demarrage les fichiers "rares" (rare = {fichier: [fonctions]}, ex.
    service.singe, hscore.singe : menus). Rend (nouveau texte, {nom: texte de la fonction}).
    Chaque fonction / fichier devient un module charge au premier appel d'une de ses
    fonctions ; au plus 2 modules restent en memoire, le plus ancien redevient des relais."""
    rare = rare or {}
    src = txt.decode("latin1")
    toks = [(m.group(0), m.start(), m.end()) for m in _LUA_TOK.finditer(src) if not m.group(0).startswith("--")]
    out, funcs, last, depth, i = [], {}, 0, 0, 0
    start = name = None
    while i < len(toks):
        t = toks[i][0]
        if t in ("function", "do", "then", "repeat"):
            if depth == 0 and t == "function" and i + 2 < len(toks) and toks[i + 2][0] == "(" \
                    and SPLIT_FUNC.match(toks[i + 1][0]):
                start, name = toks[i][1], toks[i + 1][0]
            depth += 1
        elif t in ("end", "until"):
            depth -= 1
            if depth == 0 and start is not None:
                if name not in funcs:
                    funcs[name] = src[start:toks[i][2]]
                    out.append(src[last:start])
                    last = toks[i][2]
                start = name = None
        elif t == "elseif":
            depth -= 1
        i += 1
    if depth != 0 or (len(funcs) < 2 and not rare):
        return txt, {}
    out.append(src[last:])
    body = "".join(out)
    # les fichiers rares ne sont plus charges au demarrage
    body = re.sub(r'dofile\s*\(\s*\w+\s*\.\.\s*"([^"]+)"\s*\)',
                  lambda m: ("-- (charge a la demande) " + m.group(0).replace("dofile", "dofile_")) if m.group(1) in rare else m.group(0),
                  body)
    mods = [("__fn_" + n + ".singe", [n]) for n in funcs] + [(f, ns) for f, ns in rare.items()]
    lst = ",\n  ".join("{\"%s\", {%s}}" % (f, ",".join(f'"{n}"' for n in ns)) for f, ns in mods)
    stub = ("-- gwld_tool : niveaux et menus charges a la demande (2 modules au plus en memoire)\n"
            "__gwlv_stub, __gwlv_on, __gwlv_mod = {}, {}, {}\n"
            "function __gwlv_load(f)\n"
            "  if #__gwlv_on >= 2 then\n"
            "    local old = __gwlv_on[1]\n"
            "    __gwlv_on[1] = __gwlv_on[2]; __gwlv_on[2] = nil\n"
            "    for _, k in ipairs(__gwlv_mod[old]) do _G[k] = __gwlv_stub[k] end\n"
            "  end\n"
            "  collectgarbage(\"collect\")\n"
            f"  dofile(MYDIR and (MYDIR .. f) or (\"{base}\" .. f))\n"   # Johnny Rock CD : pas de MYDIR
            "  __gwlv_on[#__gwlv_on + 1] = f\n"
            "end\n"
            f"for _, m in ipairs({{\n  {lst}\n}}) do\n"
            "  __gwlv_mod[m[1]] = m[2]\n"
            "  for _, n in ipairs(m[2]) do\n"
            "    local f = m[1]\n"
            "    __gwlv_stub[n] = function(...) __gwlv_load(f) return _G[n](...) end\n"
            "    _G[n] = __gwlv_stub[n]\n"
            "  end\n"
            "end\n")
    return (stub + body).encode("latin1"), funcs

FW_LAZY_FILES = ("service.singe", "hscore.singe")   # Framework Singe : menus de service, records
# autres fonctions lourdes appelees seulement entre les scenes (FrameworkKimmy : DLe, SAe)
FW_LAZY_NAMED = {
    "main.singe": ("getRes", "doFinish", "doIntro", "startGame", "doClear", "do2PEnd", "levelReplay",
                   "doLvlSelect", "do2P", "doDiffSelect", "setupDeathClip"),
    "moves.singe": ("setupFramesMoves",),
    "*": ("setupMoves",),                     # script du jeu : table des actions d'une scene
}
FW_LAZY_BUDGET = 24 * 1024
# appelees une fois par evenement (reglages, records, debut de partie / de scene) : relachees
# des la fin de l'appel (les autres - menus, intro - restent tant que le budget le permet)
FW_ONCE = ("readConfig", "writeConfig", "setDefault", "setSkin", "readScore", "writeScore", "resetScore",
           "getRes", "startGame", "setupMoves", "setupFramesMoves", "setupDeathClip", "levelReplay",
           "readSave", "writeSave", "loadSave", "autoSave", "initArray", "newScore", "newPercent")


def split_framework_functions(txt, vdir, log=print, only=None):
    """Framework / FrameworkKimmy (Time Gal, DL2e, DLe, SAe...) : les fonctions de premier niveau
    de service.singe / hscore.singe (menus de reglage, records) ne servent qu'a de rares moments
    mais occupent ~100 Ko de tas Lua des le demarrage (DLe : "cannot read service.singe").
    Chaque fonction devient une entree du paquet chargee a son 1er appel ; au-dela de
    FW_LAZY_BUDGET octets de bytecode charges, les plus anciennes redeviennent des relais.
    Les 'local x' de premier niveau deviennent globales (les fonctions sorties du fichier
    ne verraient plus ces variables). Retourne (texte restant, {entree: bytecode})."""
    src = txt.decode("latin1")
    toks = [(m.group(0), m.start(), m.end()) for m in _LUA_TOK.finditer(src) if not m.group(0).startswith("--")]
    cuts, funcs, locs = [], {}, []
    depth, start, name = 0, None, None
    for i, (t, a, b) in enumerate(toks):
        if t in ("function", "do", "then", "repeat"):
            if depth == 0:
                if t == "function" and i + 2 < len(toks) and re.match(r"[A-Za-z_]\w*$", toks[i + 1][0]) \
                        and toks[i + 2][0] == "(" and not (i > 0 and toks[i - 1][0] == "local"):
                    start, name = a, toks[i + 1][0]
                else:
                    start = None
            depth += 1
        elif t in ("end", "until"):
            depth -= 1
            if depth == 0 and start is not None:
                if name not in funcs and (only is None or name in only):
                    funcs[name] = src[start:b]
                    cuts.append((start, b))
                start = None
        elif t == "elseif":
            depth -= 1
        elif t == "local" and depth == 0 and i + 1 < len(toks) and toks[i + 1][0] != "function":
            locs.append((a, b))
    if depth != 0 or len(funcs) < (1 if only else 2):
        return txt, {}
    edits = sorted([(a, b, "") for a, b in cuts] + [(a, b, "") for a, b in locs])
    out, last = [], 0
    for a, b, r in edits:
        out.append(src[last:a]); out.append(r); last = b
    out.append(src[last:])
    body = "".join(out)
    ents, sizes = {}, {}
    for n, f in funcs.items():
        path = (vdir + "/__fk_" + n + ".singe").lower()
        bc = compile_lua(f.encode("latin1"), "__fk_" + n, log)
        ents[path] = bc
        sizes[n] = (path, len(bc))
    lst = ",\n  ".join('{"%s", "%s", %d, %s}' % (n, pth, sz, "true" if n in FW_ONCE else "false")
                        for n, (pth, sz) in sizes.items())
    stub = ("-- gwld_tool : fonctions chargees a la demande (memoire de la console)\n"
            "if not __gwfk then\n"
            "  __gwfk = { stub = {}, path = {}, sz = {}, on = {}, tot = 0 }\n"
            "  function __gwfk_load(n)\n"
            "    local K = __gwfk\n"
            f"    while #K.on > 0 and K.tot + K.sz[n] > {FW_LAZY_BUDGET} do\n"
            "      local old = table.remove(K.on, 1)\n"
            "      K.tot = K.tot - K.sz[old]\n"
            "      _G[old] = K.stub[old]\n"
            "    end\n"
            "    collectgarbage(\"collect\")\n"     # complete seulement si la place manque (singe.c)
            "    dofile(K.path[n])\n"
            "    K.on[#K.on + 1] = n\n"
            "    K.tot = K.tot + K.sz[n]\n"
            "  end\n"
            "end\n"
            f"for _, e in ipairs({{\n  {lst}\n}}) do\n"
            "  local n = e[1]\n"
            "  __gwfk.path[n] = e[2]\n"
            "  __gwfk.sz[n] = e[3]\n"
            "  if e[4] then\n"
            "    __gwfk.stub[n] = function(...) collectgarbage(\"collect\") dofile(e[2]) local f = _G[n] _G[n] = __gwfk.stub[n] return f(...) end\n"
            "  else\n"
            "    __gwfk.stub[n] = function(...) __gwfk_load(n) return _G[n](...) end\n"
            "  end\n"
            "  _G[n] = __gwfk.stub[n]\n"
            "end\n")
    return (stub + body).encode("latin1"), ents


def lazy_dofiles(txt, lazy):
    """Remplace dofile(MYDIR .. "hitbox-x.singe") par des fonctions relais : le fichier
    n'est lu qu'a l'appel, puis les relais sont remis en place (bytecode libere)."""
    def rep(m):
        fn = m.group(3).decode("latin1")
        if fn not in lazy:
            return m.group(0)
        # un fichier par fonction (__hb_<nom>.singe, voir pack_singe) : seule la fonction
        # appelee est chargee, puis son relais est remis en place (bytecode libere)
        names = ",".join(f'"{n}"' for n in lazy[fn])
        var = m.group(1).decode("latin1") if m.group(1) else None
        pre = (m.group(2) or b"").decode("latin1")
        # dofile(MYDIR .. "x.singe") ou chemin ecrit en entier : dofile("singe/johnnyrock/x.singe")
        d = f'{var} .. "{pre}"' if var else f'"{pre}"'
        return (f'for _, n in ipairs({{{names}}}) do local st st = function(...) collectgarbage("collect") '
                f'dofile({d} .. "__hb_" .. n .. ".singe") local r = _G[n] _G[n] = st return r(...) end _G[n] = st end').encode("latin1")
    return re.sub(rb'dofile\s*\(\s*(?:(\w+)\s*\.\.\s*)?"([^"]*/)?([^"/]+)"\s*\)',
                  lambda m: rep(m) if m.group(1) or m.group(2) else m.group(0), txt)


LZ_ONCE = re.compile(r"Get\w*Array\w*$")          # zones de tir : appelees une fois par niveau
LZ_LRU = re.compile(r"(doLevel\w*|setupLevel|doServiceMenu|printOpts|updateOpts|doHighScore\w*|"
                    r"drawHStable\w*|setLanguage|doContinue|doIntro|doGameOver|getNags|getLevels)$")
LZ_BUDGET = 48 * 1024


def _lua_lit(v):
    if v is None: return "nil"
    if isinstance(v, bool): return "true" if v else "false"
    if isinstance(v, float): return str(int(v)) if v == int(v) and abs(v) < 2**31 else repr(v)
    return _lua_str(v)


def _written_arrays(m, defs):
    """(fonction Get*Array, tableau) dont le jeu modifie des lignes apres chargement
    (ex. setupLevel agrandit les zones d'un niveau). ("*", tableau) : modifie ailleurs."""
    import luabc
    arrays = set()
    for name, (kind, proto) in defs.items():
        if kind == 1:
            for c in proto.code:
                op, a, b, cc, bx, _ = luabc.dec(c)
                if op == luabc.OP["SETGLOBAL"]:
                    arrays.add(proto.k[bx])
    out = set()

    def scan(p, fname):
        reg, last = {}, None
        for c in p.code:
            op, a, b, cc, bx, _ = luabc.dec(c)
            o = luabc.OPN[op]
            if o == "GETGLOBAL":
                reg[a] = p.k[bx]
                if LZ_ONCE.match(p.k[bx].decode("latin1")):
                    last = p.k[bx].decode("latin1")
            elif o == "GETTABLE":
                reg[a] = ("row", reg.get(b)) if reg.get(b) in arrays else None
            elif o == "SETTABLE" and isinstance(reg.get(a), tuple):
                out.add((last if fname == "setupLevel" and last else "*", reg[a][1].decode("latin1")))
            elif o == "MOVE":
                reg[a] = reg.get(b)
            elif o not in ("SETGLOBAL", "EQ", "LT", "LE", "TEST", "JMP", "RETURN", "FORLOOP",
                           "FORPREP", "SETLIST", "SETUPVAL", "SETTABLE"):
                reg[a] = None
        for q in p.p:
            scan(q, fname)

    for fp in m.p:
        scan(fp, "")
    for name, (kind, proto) in defs.items():
        if kind != 1:
            scan(proto, name)
    return out


def _const_hitbox_source(fname, order, G, box_call, keep=()):
    """resultat de luabc.run_constant -> source Lua equivalente avec __gwboxf"""
    import luabc
    def row(t):
        if not isinstance(t, luabc.Table): raise luabc.Fail("ligne")
        n = len(t.d)
        vals = []
        for i in range(1, n + 1):
            v = t.d.get(float(i))
            if not isinstance(v, float) or v != int(v): raise luabc.Fail("valeur")
            vals.append(int(v))
        return vals

    def rows(t):
        out = {}
        for k, v in t.d.items():
            if not isinstance(k, float) or k != int(k) or k < 1: raise luabc.Fail("cle de ligne")
            out[int(k)] = row(v)                  # ligne vide {} : presente, longueur 0
        return out

    code = [f"{n.decode('latin1')} = nil" for n in order]
    for nb in order:
        name, v = nb.decode("latin1"), G[nb]
        if not isinstance(v, luabc.Table):
            code.append(f"{name} = {_lua_lit(v)}"); continue
        if not v.d:
            code.append(f"{name} = {{}}"); continue
        nested = any(isinstance(x, luabc.Table) and any(isinstance(y, luabc.Table) for y in x.d.values())
                     for x in v.d.values())
        if not nested:
            blob = _box_blob(rows(v), name not in keep)
            if blob is None: raise luabc.Fail("format")
            code.append(f"{name} = {box_call(blob)}")
        else:
            code.append(f"{name} = {{}}")
            for k in sorted(v.d):
                if not isinstance(k, float) or k != int(k) or k < 1: raise luabc.Fail("cle")
                blob = _box_blob(rows(v.d[k]), name not in keep)
                if blob is None: raise luabc.Fail("format")
                code.append(f"{name}[{int(k)}] = {box_call(blob)}")
    return f"function {fname}()\n" + "\n".join(code) + "\nend\n"


COPS_BEFORE = b"""
mainBezelLoaded = function() return true end
controllerGetPadding = function() return 100 end
controllerHowMany = function() return 0 end
do  -- le script quitte si les 15 pistes du CD de musique manquent : elles ne sont pas dans le paquet (jeu sans musique)
  local sz, attr = { 5718321,773155,876943,962292,908663,1145205,9215215,2682066,1380974,4827819,1389393,2086510,3477034,102841,295935 }, lfs.attributes
  lfs.attributes = function(p, ...)
    local n = tonumber(string.match(tostring(p), 'CD/track([0-9]+)') or '')
    if n and sz[n] then return { size = sz[n], mode = 'file' } end
    return attr(p, ...)
  end
end
do  -- ecran 896x504 avec cadre decoratif (image du jeu : 172..724 x 50..419) -> la console ne montre que l'image
  local X, Y, W, H = 172, 50, 552, 369
  local res, fp, sd, sdf, ol, ob = setOverlayResolution, fontPrint, spriteDraw, spriteDrawFrame, overlayLine, overlayBox
  setOverlayResolution = function() return res(W, H) end
  setOverlaySize = function() return res(W, H) end
  overlayGetWidth = function() return 896 end
  overlayGetHeight = function() return 504 end
  fontPrint = function(x, y, t) return fp(x - X, y - Y, t) end
  spriteDraw = function(x, y, p, ...)
    if p == sprCursor then  -- viseur du jeu trop petit a l'ecran de la console : croix dessinee
      local cx, cy = mouse1x - X, mouse1y - Y
      colorForeground(255, 40, 40)
      ob(cx - 15, cy - 1, cx - 5, cy + 1) ob(cx + 5, cy - 1, cx + 15, cy + 1)
      ob(cx - 1, cy - 15, cx + 1, cy - 5) ob(cx - 1, cy + 5, cx + 1, cy + 15)
      return
    end
    return sd(x - X, y - Y, p, ...)
  end
  spriteDrawFrame = function(x, y, f, p) return sdf(x - X, y - Y, f, p) end
  overlayLine = function(a, b, c, d)
    if c <= X or a >= X + W or d < Y or b > Y + H then return end
    return ol(a - X, b - Y, c - X, d - Y)
  end
  overlayBox = function(a, b, c, d) return ob(a - X, b - Y, c - X, d - Y) end
  __gwbox, __gwprint = ob, fp
end
"""
COPS_AFTER = b"""
do
  local press, release, move, level = onInputPressed, onInputReleased, onMouseMoved, setupLevel
  local box, prt = __gwbox, __gwprint
  mouseIndexSelect = function()
    player1index, player2index, player3index = 0, -2, 0
    p1Active, p2Active, p3Active = true, false, true
    triggers, controllerTriggers = {}, {}
    playerSelect = -1
    lvlState = lvlEnd
    gameflow = stateStartup
  end
  onInputPressed = function(k, i)
    if k == SWITCH_BUTTON1 and p1Active and (iLives or 0) > 0 and bReloadDisabled == false and iBullets and iBullets < dip_MaxBullets
       and not bPause and (currentLevel == levelDoLevels or currentLevel == levelPractice) then doReload() end
    return press(k, i)
  end
  onInputReleased = function(k, i)
    if k == SWITCH_BUTTON3 then p3BUTTON3 = false end
    return release(k, i)
  end
  onMouseMoved = function(x, y, rx, ry, i)
    move(x + 172, y + 50, rx, ry, i)
    mouse3x, mouse3y = mouse1x, mouse1y
  end
  -- le cadre a un afficheur, des voyants de balles et de vies : en bas et en haut de l'image a la place
  local function txt(x, y, t)
    colorForeground(0, 0, 0) prt(x + 2, y + 2, t)
    colorForeground(255, 152, 0) prt(x, y, t)
  end
  drawVFD = function(t)
    local lead = string.match(t, '^ *')
    local s = string.gsub(string.sub(t, #lead + 1), ' +$', '')
    if s == '' then return end
    fontSelect(font18)
    local w = #s * 10
    local x = (552 - w) / 2
    if string.match(s, '^[0-9]+$') or string.sub(s, 1, 3) == 'CR.' then x = #lead > 8 and 540 - w or 12 end
    txt(x, 344, s)
  end
  drawAttractStuff = function()
    if iCredits == 0 then drawVFD('INSERT COIN') else drawVFD('CREDITS ' .. iCredits .. '  PRESS START') end
  end
  drawLives = function()
    iLives = math.max(iLives, 0)
    fontSelect(font18)
    txt(12, 8, 'LIVES ' .. iLives)
  end
  drawBullets = function()
    if iBullets <= 0 or iLives <= 0 then return end
    colorForeground(255, 255, 50)
    for k = 1, math.min(iBullets, 6) do box(542 - k * 12, 10, 549 - k * 12, 26) end
  end
  drawFuel = function()
    fontSelect(font18)
    txt(120, 344, 'FUEL')
    colorForeground(90, 50, 0) box(215, 346, 394, 362)
    colorForeground(255, 152, 0) box(215, 346, 215 + 179 * math.max(fuelLeft, 0) / fuelMax, 362)
  end
  fontFormatted2 = function(t, x, y, f, r, g, b, r2, g2, b2)
    fontSelect(f)
    colorForeground(r2, g2, b2)
    fontPrint(x - 1, y - 1, t) fontPrint(x + 2, y + 2, t)
    colorForeground(r, g, b)
    fontPrint(x, y, t)
  end
end
"""


def cops_fix(txt):
    """Cops (Hypseus MP) : un seul joueur tire ET conduit (le jeu reserve la conduite a un 2e peripherique) ; pas d'ecran
    de choix des peripheriques ; le script refuse de demarrer sans le cadre decoratif d'Hypseus."""
    m = re.search(rb"(?m)^dofile[(]MYDIR [.][.] .cops[.]bin.[)]", txt)
    if not m:
        return txt
    return txt[:m.start()] + COPS_BEFORE + m.group(0) + bytes([10]) + COPS_AFTER + txt[m.end():]


def convert_lua_bin(data, vdir, pk, log=print):
    """Programme Singe livre compile (bytecode Lua 5.1 standard, jeux American Laser Games
    "Multiplayer Edition") : rien n'est dechiffre, le bytecode est seulement reecrit.
    - nombres double -> float (Lua de la console) ;
    - fonctions Get*Array (zones de tir) : executees sur le PC, remplacees par des donnees
      __gwboxf, et chargees a la demande (une entree du paquet par fonction) ;
    - fonctions de niveau / menus lourdes : chargees a la demande (budget LZ_BUDGET).
    Rend (bytecode principal, prelude Lua a executer avant)."""
    import luabc
    m = luabc.load(data)
    mods = {}                                  # nom -> (kind, taille)
    defs = {}                                  # nom -> proto (dernier defini)
    ndef = {}
    nconst = nfail = 0
    for fp in m.p:
        for j, name, _, _ in luabc.toplevel_globals(fp):
            ndef[name] = ndef.get(name, 0) + 1
            kind = 1 if LZ_ONCE.match(name) else 2 if LZ_LRU.match(name) else 0
            if not kind:
                continue
            defs[name] = (kind, fp.p[j])
            fp.p[j] = luabc.stub_proto(name)
    written = _written_arrays(m, defs)
    if written:
        log("  tableaux modifies par le jeu (format complet) : " + ", ".join(sorted(f"{a}/{b}" for a, b in written)))
    # grosses fonctions en chaine if/elseif (setupLevel : 20-33 Ko, un seul bloc de code trop
    # grand pour le tas morcele) : une fonction par branche, chargee pour son niveau seulement
    for name in list(defs):
        kind, proto = defs[name]
        if kind == 2 and luabc.size(proto) > 12000:
            try:
                disp, parts = luabc.split_chain(proto, name)
            except luabc.Fail as e:
                log(f"  {name} : non decoupe ({e})")
                continue
            defs[name] = (kind, disp)
            for pn, pp in parts:
                defs[pn] = (3, pp)
            log(f"  {name} : {luabc.size(proto) // 1024} Ko -> {luabc.size(disp) // 1024} Ko + {len(parts)} branches")
    bx = 0
    for name, (kind, proto) in defs.items():
        entry = f"{vdir}/__lz_{name}.singe".lower()
        body = None
        if kind == 1:
            try:
                order, G = luabc.run_constant(proto)
                blobs = []

                def box_call(blob):
                    nonlocal bx
                    path = f"{vdir}/__bx_{bx}.bin".lower(); bx += 1
                    blobs.append((path, blob))
                    return f'__gwboxf("{path}")'
                keep = {b for a, b in written if a in (name, "*")}
                src = _const_hitbox_source(name, order, G, box_call, keep)
                out = compile_lua(src.encode("latin1"), "__lz_" + name, log)
                if out[:1] == b"\x1b":
                    body = out
                    for p, b in blobs:
                        pk.add(p, TYPE_DATA, b, comp=False)
                    nconst += 1
            except luabc.Fail as e:
                nfail += 1
                log(f"  {name} : garde tel quel ({e})")
        if body is None:
            body = luabc.dump(luabc.define_chunk(name, proto))
        pk.add(entry, TYPE_SCRIPT, body)
        mods[name] = (1 if kind == 3 else kind, len(body), entry)
    # tableau appele mais jamais defini alors qu'un voisin est defini deux fois (Fast Draw :
    # le fichier du niveau Sheriff15 definit GetArraySheriff16, copie de celui du 16) -> alias
    aliases, used = [], set()
    def _consts(p):
        for k in p.k:
            if isinstance(k, bytes): used.add(k.decode("latin-1"))
        for q in p.p: _consts(q)
    _consts(m)
    for _k, _p in defs.values(): _consts(_p)
    dups = [n for n, c in ndef.items() if c > 1 and LZ_ONCE.match(n)]
    for miss in sorted(u for u in used if LZ_ONCE.match(u) and u not in ndef):
        stem = re.sub(r"\d+\w*$", "", miss)
        cand = [d for d in dups if re.sub(r"\d+\w*$", "", d) == stem]
        if len(cand) == 1:
            aliases.append(f"{miss} = function(...) return {cand[0]}(...) end\n")
            log(f"  {miss} absent du jeu : alias de {cand[0]} (defini deux fois)")
    main = luabc.dump(m)
    log(f"  bytecode : {len(data) // 1024} Ko -> {len(main) // 1024} Ko au demarrage ; "
        f"{len(defs)} fonctions a la demande ({nconst} zones de tir en donnees, {nfail} gardees)")
    lst = ",\n  ".join(f'{n}={{"{e}",{k},{s}}}' for n, (k, s, e) in sorted(mods.items()))
    prelude = (
        "-- gwld_tool : fonctions chargees a la demande (programme compile)\n"
        f"__gwlz_mods = {{\n  {lst}\n}}\n"
        + "".join(aliases) +
        "__gwlz_stub, __gwlz_on = {}, {}\n"
        "function __gwlz(n, ...)\n"
        "  local m = __gwlz_mods[n]\n"
        "  local st = __gwlz_stub[n]\n"
        "  if not st then st = _G[n]; __gwlz_stub[n] = st end\n"
        "  if _G[n] ~= st and _G[n] ~= nil then return _G[n](...) end\n"
        "  if m[2] == 1 then\n"
        "    collectgarbage(\"collect\")\n"
        "    dofile(m[1])\n"
        "    local f = _G[n]; _G[n] = st\n"
        "    return f(...)\n"
        "  end\n"
        "  local on, tot = __gwlz_on, 0\n"
        "  for i = 1, #on do tot = tot + __gwlz_mods[on[i]][3] end\n"
        f"  while #on > 0 and (#on >= 2 or tot + m[3] > {LZ_BUDGET}) do\n"
        "    local old = table.remove(on, 1)\n"
        "    tot = tot - __gwlz_mods[old][3]\n"
        "    _G[old] = __gwlz_stub[old]\n"
        "  end\n"
        "  collectgarbage(\"collect\")\n"
        "  dofile(m[1])\n"
        "  on[#on + 1] = n\n"
        "  return _G[n](...)\n"
        "end\n")
    return main, prelude


def pack_singe(game_dir, title, out_dir, gwli_text=None, script=None, log=print):
    """Empaquete un jeu Singe 2 (dossier du jeu + Framework voisin)."""
    game_dir = os.path.abspath(game_dir)
    gid = os.path.basename(game_dir)
    root = os.path.dirname(game_dir)               # contient aussi Framework/
    if script is None:
        cand = os.path.join(game_dir, gid + ".singe")
        script = cand if os.path.isfile(cand) else next(
            os.path.join(game_dir, f) for f in sorted(os.listdir(game_dir)) if f.lower().endswith(".singe"))
    vbase = "singe/" + gid
    pk = Pack(gid, KIND_SINGE, (vbase + "/" + os.path.basename(script)).lower())
    if gwli_text:
        pk.add("index.gwli", TYPE_INDEX, gwli_text.encode(), comp=False)

    # quel dossier d'images : Minimal > Lores > Overlay
    ovl = os.path.join(game_dir, "Overlay")
    use_ovl = None
    for sub in ("Minimal", "Lores", ""):
        d = os.path.join(ovl, sub) if sub else ovl
        if os.path.isdir(d) and any(f.lower().endswith(".png") for f in os.listdir(d)):
            use_ovl = d; break
    # la console force l'affichage "Minimal" (overlay 360x240) ; sans dossier Minimal
    # (Time Gal, Ninja Hayate...), les images Lores (faites pour 360x240) en tiennent lieu
    lores_as_min = bool(use_ovl) and os.path.basename(use_ovl) == "Lores"
    scale_x = 320 / OVL_W if use_ovl and (use_ovl.endswith("Minimal") or lores_as_min) else 1.0
    # FrameworkKimmy (DLe, SAe) : dip_Res = 1 -> superposition 320x240 (= ecran de la console) et
    # images Overlay/Lores a leur taille (dip_Res 0 = 640x480, images 200x200 de 40 Ko : memoire saturee)
    kimmy = re.search(rb"FrameworkKimmy", open(script, "rb").read()) is not None and         os.path.isdir(os.path.join(root, "FrameworkKimmy"))
    if kimmy:
        lores = os.path.join(ovl, "Lores")
        use_ovl = lores if os.path.isdir(lores) else use_ovl
        lores_as_min, scale_x = False, 1.0
        log("  FrameworkKimmy : resolution Lores (320x240), images Lores seulement")

    lazy = lazy_hitbox_map(game_dir)
    if lazy:
        log(f"  chargement a la demande : {len(lazy)} fichiers de zones de tir")

    # programme livre compile (jeux "MP" a .bin) : bytecode Lua 5.1 standard reecrit
    bc_main, bc_prelude = {}, {}
    for fn in sorted(os.listdir(game_dir)):
        bp = os.path.join(game_dir, fn)
        if fn.lower().endswith(".bin") and open(bp, "rb").read(4) == b"\x1bLua":
            raw = open(bp, "rb").read()
            if raw[5] not in (0, 0x0F):      # 0x0F : masque d Hypseus (Cops), lu par luabc
                log(f"  {fn} : format Lua modifie (0x{raw[5]:02X}), non pris en charge")
                continue
            bc_main[bp], bc_prelude[bp] = convert_lua_bin(raw, vbase, pk, log)

    stats = {}
    cfg_hash = hashlib.md5()
    def add_tree(src_dir, vdir):
        for r, ds, fs in os.walk(src_dir):
            rel_r = os.path.relpath(r, src_dir)
            if rel_r.split(os.sep)[0].lower() == "video":
                continue
            for fn in sorted(fs):
                p = os.path.join(r, fn)
                rel = os.path.relpath(p, src_dir).replace(os.sep, "/")
                vpath = vdir + "/" + rel
                low = fn.lower()
                # Singe 1 (Time Gal, Ninja Hayate 2010) : son et index Daphne de la video poses a cote
                # (hayate.ogg 25 min, hayate.dat) -> pas dans le paquet
                if low.endswith((".ogg", ".dat")) and os.path.isfile(os.path.join(r, os.path.splitext(fn)[0] + ".m2v")):
                    continue
                try:
                    if low.endswith(".bin") and p in bc_main:
                        pk.add(vpath, TYPE_SCRIPT, bc_main[p], comp=False)
                        k = "scripts"
                    elif low.endswith(SCRIPT_EXT):
                        txt = open(p, "rb").read()
                        if txt[:4] == b"Lua" and len(txt) > 12 and txt[5] == 0 and txt[11] == 0 and txt[10] == 8:
                            # script livre compile (Singe 1 : Time Gal, Ninja Hayate) : bytecode Lua 5.1
                            # standard -> nombres en float, sans infos de debug (Lua de la console)
                            import luabc
                            m = luabc.load(txt)
                            bad = luabc.float_issues(m)
                            if bad:
                                log(f"  {fn} : nombres non representables en float : {bad[:5]}")
                            txt = luabc.dump(m)
                            log(f"  {fn} : bytecode Lua 5.1 reecrit pour la console ({len(txt) // 1024} Ko)")
                        for bp, pre in bc_prelude.items():   # avant dofile(... "x.bin")
                            txt = re.sub(rb'(dofile\s*\([^\n]*"' + re.escape(os.path.basename(bp).encode()) + rb'"\s*\))',
                                         lambda mm: pre.encode("latin1") + b"\n" + mm.group(1), txt, count=1)
                        # la console utilise toujours l'affichage "Minimal" du framework
                        txt = re.sub(rb"(\bdip_MinimalOverlay\s*=\s*)0", rb"\g<1>1", txt)
                        if kimmy and fn.lower() == "globals.singe":
                            txt = re.sub(rb"(?m)^(dip_Res\s*=\s*)\d+", rb"\g<1>1", txt)   # valeur par defaut (voir .cfg)
                        txt = recal_loops(txt)
                        txt = choice_skip_fix(txt)
                        txt = spacepirates_title_fix(txt)
                        txt = cops_fix(txt)
                        if lazy:
                            txt = lazy_dofiles(txt, lazy)
                        if re.match(r"(\w+-)?hit(box|map)", fn.lower()):
                            if lazy:
                                bl = []
                                base = os.path.splitext(rel)[0].replace("/", "_")
                                txt = compact_hitbox_functions(txt, bl, (vdir + "/__bx_" + base + "_").lower(),
                                                               _elem_written(game_dir))
                                for bp, bb in bl:
                                    pk.add(bp, TYPE_DATA, bb, comp=False)
                            else:
                                txt = compact_hitbox_functions(txt)
                        if lazy and fn in lazy and os.path.dirname(p) == game_dir:
                            # fichier de zones de tir charge a la demande : une entree par fonction
                            for nm, body in lua_function_texts(txt.decode("latin1")).items():
                                pk.add(vdir + "/" + os.path.dirname(rel) + ("/" if os.path.dirname(rel) else "") + "__hb_" + nm + ".singe",
                                       TYPE_SCRIPT, compile_lua(body.encode("latin1"), "__hb_" + nm, log))
                            stats["scripts"] = stats.get("scripts", 0) + 1
                            continue
                        if lazy and os.path.abspath(p) == os.path.abspath(script):
                            rare = {}
                            for rf in ("service.singe", "hscore.singe"):
                                rp = os.path.join(game_dir, rf)
                                if os.path.isfile(rp):
                                    ns = lua_toplevel_functions(open(rp, "rb").read().decode("latin1"))
                                    if ns:
                                        rare[rf] = ns
                            txt, lv = split_level_functions(txt, rare, (vdir + "/" + os.path.dirname(rel) + ("/" if os.path.dirname(rel) else "")).lower())
                            if rare:
                                log(f"  charges a la demande : {', '.join(rare)}")
                            for nm, body in lv.items():
                                pk.add(vdir + "/" + os.path.dirname(rel) + ("/" if os.path.dirname(rel) else "") + "__fn_" + nm + ".singe",
                                       TYPE_SCRIPT, compile_lua(body.encode("latin1"), "__fn_" + nm, log))
                            if lv:
                                log(f"  {len(lv)} fonctions de niveau chargees a la demande")
                        in_fw = os.path.basename(r).lower().startswith("framework")
                        fw_game = in_fw or (os.path.abspath(p) == os.path.abspath(script) and
                                            re.search(rb"/Framework\w*/globals\.singe", txt) is not None)
                        if fw_game and (fn.lower() in FW_LAZY_FILES or fn.lower() in FW_LAZY_NAMED or not in_fw):
                            only = None if (in_fw and fn.lower() in FW_LAZY_FILES) else                                 set(FW_LAZY_NAMED.get(fn.lower() if in_fw else "*", ()))
                            txt, fk = split_framework_functions(txt, os.path.dirname(vpath), log, only)
                            for ep, eb in fk.items():
                                pk.add(ep, TYPE_SCRIPT, eb)
                            if fk:
                                log(f"  {fn} : {len(fk)} fonctions chargees a la demande")
                        txt = compile_lua(txt, vpath, log)
                        # jeux plus anciens (Time Gal, Ninja Hayate...) : variable absente -> on l'ajoute
                        if os.path.abspath(p) == os.path.abspath(script) and \
                                not re.search(rb"\bdip_MinimalOverlay\s*=", txt):
                            txt = re.sub(rb"(dofile\s*\(\s*BASEDIR[^\n]*globals\.singe)",
                                         rb"dip_MinimalOverlay = 1\r\n\1", txt, count=1)
                        pk.add(vpath, TYPE_SCRIPT, txt)
                        k = "scripts"
                    elif low.endswith(".png"):
                        if os.path.dirname(p).startswith(ovl) and os.path.dirname(p) != use_ovl:
                            continue                      # autres resolutions : inutiles
                        if kimmy and re.search(r"[\\/]skin[\\/][^\\/]+[\\/]overlay([\\/]ultralo)?$", os.path.dirname(p), re.I):
                            continue                      # skin : seul Overlay/Lores sert en dip_Res 1
                        if lores_as_min and os.path.dirname(p) == use_ovl:
                            vpath = re.sub(r"/overlay/lores/", "/Overlay/Minimal/", vpath, flags=re.I)
                        raw, (w, h, sw, sh) = encode_image(p, scale_x if p.startswith(ovl) else 1.0,
                                                           2 / 3 if (lores_as_min and os.path.dirname(p) == use_ovl) else 1.0)
                        pk.add(vpath, TYPE_IMAGE, raw, w=w, h=h, sw=sw, sh=sh)
                        k = "images"
                    elif low.endswith((".ttf", ".otf")):
                        fdata = open(p, "rb").read()
                        if (lazy or bc_main) and (fdata[:4] == b"OTTO" or low.endswith(".otf")):
                            only = FONT_CHARS.get(os.path.basename(p).lower())
                            fdata = subset_font(fdata, [ord(c) for c in only] if only else range(32, 97))
                        elif (lazy or bc_main) and low.endswith(".ttf"):
                            fdata = strip_ttf(fdata)     # jeux au pistolet : memoire tres juste
                        elif low.endswith(".ttf") and len(fdata) > 20000:
                            # grosses polices (skin du FrameworkKimmy : DLe/SAe 58 + 54 Ko, tenues en memoire
                            # entieres) : caracteres 32-255 seulement, sans hinting ni crenage
                            cands = [strip_ttf(fdata), subset_font(fdata, range(32, 256), upper_alias=False)]
                            fdata = min(cands + [fdata], key=len)
                        pk.add(vpath, TYPE_FONT, fdata)
                        k = "polices"
                    elif low.endswith((".wav", ".ogg", ".mp3")):
                        raw, nsmp = encode_sound(p)
                        pk.add(vpath, TYPE_SOUND, raw, comp=False, extra=nsmp)
                        k = "sons"
                    elif low.endswith(DATA_EXT):
                        data = open(p, "rb").read()
                        if low.endswith(".cfg") and "--freeplay" not in sys.argv:
                            # pas de partie gratuite : 1 piece = 1 credit (SELECT sur la console)
                            data = re.sub(rb"(\bdip_CoinsPerCredit\s*=\s*)0\b", rb"\g<1>1", data)
                        if low.endswith(".cfg") and kimmy:
                            data = re.sub(rb"(\bdip_Res\s*=\s*)\d+", rb"\g<1>1", data)
                        if low.endswith(".cfg"):
                            cfg_hash.update(vpath.lower().encode() + data)
                        pk.add(vpath, TYPE_DATA, data)
                        if low.endswith(".ram"):
                            sld_image(pk, data, log)
                        k = "donnees"
                    else:
                        continue
                    stats[k] = stats.get(k, 0) + 1
                except Exception as e:
                    log(f"  ignore {rel} : {e}")

    add_tree(game_dir, vbase)
    for fwn in ("Framework", "FrameworkKimmy"):
        fw = os.path.join(root, fwn)
        if os.path.isdir(fw):
            add_tree(fw, "singe/" + fwn.lower())
    # Dossier de sauvegarde sur la console (/data/laserdisc/<id>) : propre a chaque script
    # (Chantze et Triad ne partagent plus leurs reglages) et change quand les .cfg
    # du paquet changent, pour que les anciens reglages copies ne soient pas reutilises.
    fm = flash_map(script, game_dir, log)
    if fm:
        pk.add("__flash.bin", TYPE_DATA, fm, comp=False)
        log(f"  carte des cibles : {len(fm) // 1024} Ko")
    stem = os.path.splitext(os.path.basename(script))[0]
    pk.gid = (stem[:26] + "_" + cfg_hash.hexdigest()[:4])
    out = os.path.join(out_dir, title + ".gwlp")
    size = pk.write(out)
    log(f"  {', '.join(f'{v} {k}' for k, v in sorted(stats.items()))}")
    log(f"OK : {out} ({size / 1024:.0f} Ko, images depuis {os.path.relpath(use_ovl, game_dir) if use_ovl else '-'})")
    return out


# ---------------------------------------------------------------------------
# Captain Power (Widge) : le script lit la couleur de la video sous le viseur a CHAQUE image (60 im/s) et
# compte une touche quand elle alterne (cible qui clignote une image sur deux : pMatch1/pMatch2). La video
# du .gwld est a 24 im/s : le clignotement y est perdu. On releve donc ici, sur la source a 59,94 im/s,
# les pixels "allumes" (seuils pMatch du script) qui ne sont pas fixes, par cases de 8x8 sur une image
# 160x120, image par image ; le core repond a vldpGetYUVPixel avec cette carte.
# Format "__flash.bin" : "GWFL", premiere image (u32), nombre d'images (u32), blocs de 64 images :
# table des positions (u32 par bloc + 1), puis fiches [image u32][300 bits = 38 octets].
FL_W, FL_H, FL_C = 160, 120, 8

def _pmatch(text):
    m1 = re.search(r"pMatch1\s*=\s*\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}", text)
    m2 = re.search(r"pMatch2\s*=\s*\{\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\}", text)
    if not m1: return None
    return [tuple(int(x) for x in m.groups()) for m in (m1, m2) if m]

def _find_media(rel, dirs):
    rel = rel.replace("\\", "/")
    for d in dirs:
        for r in (rel, os.path.basename(rel), "video/" + os.path.basename(rel)):
            q = os.path.join(d, r)
            if os.path.isfile(q): return q
    return None

def flash_map(script, game_dir, log=print):
    try:
        import numpy as np
    except ImportError:
        log("  carte des cibles : numpy absent"); return None
    text = open(script, encoding="latin-1").read()
    pm = _pmatch(text)
    if not pm: return None
    ff = os.path.splitext(script)[0] + ".txt"
    if not os.path.isfile(ff): return None
    dirs = [game_dir]
    d = game_dir
    for _ in range(5):
        d = os.path.dirname(d); dirs.append(d)
    for k in list(dirs):
        if os.path.isdir(k):
            for sub in os.listdir(k):
                if os.path.isdir(os.path.join(k, sub)) and sub.lower() in ("video", "captain power"): dirs.append(os.path.join(k, sub))
    ents = []
    for ln in open(ff, encoding="latin-1").read().splitlines()[1:]:
        p = ln.split(None, 1)
        if len(p) == 2 and p[0].lstrip("-").isdigit(): ents.append((int(p[0]), p[1].strip()))
    recs = {}
    for off, rel in ents:
        src = _find_media(rel, dirs)
        if not src:
            log(f"  carte des cibles : {rel} introuvable"); continue
        if os.path.getsize(src) < 50 * 1024 * 1024: continue      # titres / fin : pas de cibles
        log(f"  carte des cibles (60 im/s) : {os.path.basename(src)} ...")
        pr = subprocess.Popen(["ffmpeg", "-v", "error", "-i", src, "-vf", f"scale={FL_W}:{FL_H}:flags=area",
                               "-pix_fmt", "yuv444p", "-f", "rawvideo", "-"], stdout=subprocess.PIPE, stdin=subprocess.DEVNULL)
        fs = FL_W * FL_H * 3
        win = []                      # 3 dernieres images (masques HIGH)
        n = 0
        def emit(fi, prev, cur, nxt):
            fl = cur & ~(prev & nxt)                      # pas allume 3 images de suite (rouge fixe)
            if not fl.any(): return
            cells = fl.reshape(FL_H // FL_C, FL_C, FL_W // FL_C, FL_C).any(axis=(1, 3))
            if cells.sum() == 0: return
            recs[off + fi] = np.packbits(cells.reshape(-1)).tobytes()
        while True:
            b = pr.stdout.read(fs)
            if len(b) < fs: break
            a = np.frombuffer(b, np.uint8).reshape(3, FL_H, FL_W).astype(np.int16)
            y, u, v = a
            hi = np.zeros((FL_H, FL_W), bool)
            for (my, mu, mv) in pm:
                hi |= (y >= my) & (u < mu) & (v >= mv)
            win.append(hi)
            if len(win) == 3:
                emit(n - 1, win[0], win[1], win[2]); win.pop(0)
            n += 1
        pr.wait()
        log(f"    {n} images, {sum(1 for k in recs if off <= k < off + n)} avec cible")
    if not recs: return None
    keys = sorted(recs)
    f0, f1 = keys[0], keys[-1] + 1
    nb = (f1 - f0 + 63) // 64
    body = bytearray(); offs = []
    ki = 0
    for bi in range(nb):
        offs.append(len(body))
        while ki < len(keys) and keys[ki] < f0 + (bi + 1) * 64:
            body += struct.pack("<I", keys[ki]) + recs[keys[ki]]; ki += 1
    offs.append(len(body))
    hdr = b"GWFL" + struct.pack("<II", f0, f1 - f0)
    tab = b"".join(struct.pack("<I", 12 + 4 * (nb + 1) + o) for o in offs)
    return hdr + tab + bytes(body)


def pack_index(gid, title, out_dir, gwli_text):
    """Paquet minimal : identifiant + index des clips (jeux a ROM)."""
    pk = Pack(gid, KIND_ROM, "")
    pk.add("index.gwli", TYPE_INDEX, gwli_text.encode(), comp=False)
    out = os.path.join(out_dir, title + ".gwlp")
    pk.write(out)
    return out


# ---------------------------------------------------------------------------
def frame_hashes(path):
    with open(path, "rb") as f:
        magic, ver, nf, off0 = struct.unpack("<4sIIi", f.read(16))
        if magic != b"GWLD" or ver not in (1, 3):
            return None
        offs = struct.unpack(f"<{nf}I", f.read(nf * 4))
        hs = []
        for o in offs:
            f.seek(o)
            (n,) = struct.unpack("<I", f.read(4))
            hs.append(hashlib.md5(f.read(n)).digest())
    return nf, off0, hs


def detect(hs):
    nf = len(hs)
    same = [False] + [hs[i] == hs[i - 1] for i in range(1, nf)]
    iso = [i for i in range(2, nf - 1) if same[i] and not same[i - 1] and not same[i + 1]]
    moving = sum(1 for i in range(1, nf) if not same[i])
    expected = moving / 1001.0
    if expected < 3:
        return 0, f"video trop courte ({nf} images) pour decider"
    bins = [0] * 1001
    for i in iso:
        for d in (-2, -1, 0, 1, 2):
            bins[(i + d) % 1001] += 1
    best = max(range(1001), key=lambda k: bins[k])
    aligned = sum(1 for i in iso if min((i - best) % 1001, (best - i) % 1001) <= 2)
    background = len(iso) * 5 / 1001.0
    excess = aligned - background
    info = f"{len(iso)} doublons isoles, {aligned} alignes sur 1001 (attendus pour 23,976 : ~{expected:.0f})"
    if excess >= 0.6 * expected and aligned >= 3 * max(background, 1):
        return 23976, info
    if excess <= 0.15 * expected:
        return 29970, info
    return 0, info


def run_cadence(d, force):
    for fn in sorted(os.listdir(d)):
        if not fn.lower().endswith(".gwld"):
            continue
        p = os.path.join(d, fn)
        gi = os.path.splitext(p)[0] + ".gwli"
        if os.path.exists(gi) and not force:
            print(f"{fn} : .gwli deja present, ignore")
            continue
        r = frame_hashes(p)
        if r is None:
            print(f"{fn} : pas un .gwld v1, ignore")
            continue
        nf, off0, hs = r
        gid = ""
        tp = os.path.splitext(p)[0] + ".txt"
        if os.path.exists(tp):
            gid = open(tp, encoding="utf-8", errors="ignore").read().split()[0:1]
            gid = gid[0] if gid else ""
        e = catalog_entry(gid) if gid else None
        if e and e[4] in ROM_KINDS:
            write_gwli(gi, [(off0, 0, nf, 29970)], "jeu a ROM : disque numerote a 29,97 i/s ; un seul clip suppose")
            print(f"{fn} : jeu a ROM ({gid}) -> 29,970 i/s")
            continue
        fps, info = detect(hs)
        if fps == 0:
            print(f"{fn} : INDECIS ({info}) -> pas d'index ecrit")
            continue
        write_gwli(gi, [(off0, 0, nf, fps)], f"devine par --cadence : {info} ; un seul clip suppose")
        print(f"{fn} : {fps / 1000:.3f} i/s ({info})")


# ===========================================================================
# Jaquettes (covers) pour le menu de la console
# ===========================================================================
COVER_W, COVER_H = 133, 100          # le menu accepte au plus 186 x 100


def gwld_frame_offsets(path):
    """(nombre d'images, table des positions) d'un .gwld v1 ou v2."""
    with open(path, "rb") as f:
        magic, ver, nf, f3 = struct.unpack("<4sIIi", f.read(16))
        if magic != b"GWLD" or nf == 0:
            return 0, []
        if ver in (1, 3):
            pos = 16
        elif ver == 2:
            pos = 24 + f3 * 16
        else:
            return 0, []
        f.seek(pos)
        offs = struct.unpack(f"<{nf}I", f.read(nf * 4))
    return nf, offs


def make_link(link_path, video_name, gid):
    """Jeu sans video a lui : petit .gwld "GWLK" qui designe la video d'un autre jeu
    (meme dossier) + son .txt d'identifiant."""
    data = b"GWLK" + struct.pack("<I", 1) + os.path.basename(video_name).encode("utf-8") + b"\0"
    open(link_path, "wb").write(data)
    open(os.path.splitext(link_path)[0] + ".txt", "w", encoding="utf-8").write(gid + "\n")
    print(f"{os.path.basename(link_path)} -> {os.path.basename(video_name)} [{gid}]")


IMG_EXT = (".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp")


def _norm(s):
    return re.sub(r"[^a-z0-9]", "", s.lower())


def find_cover_image(roms_dir, stem, gid, files):
    """Image fournie par l'utilisateur dans le dossier roms : meme nom que le jeu
    (ponctuation et majuscules ignorees), ou nom de l'identifiant (lair.png)."""
    keys = {_norm(stem)}
    if gid:
        keys.add(_norm(gid))
        e = catalog_entry(gid)
        if e:
            keys.add(_norm(e[1]))
    for f in files:
        b, ext = os.path.splitext(f)
        if ext.lower() in IMG_EXT and _norm(b) in keys:
            return os.path.join(roms_dir, f)
    return None


def image_to_cover(src, out):
    """Image quelconque -> JPEG baseline 4:2:0 qui tient dans 186x100 (format du menu)."""
    try:
        from PIL import Image
        im = Image.open(src)
        if im.mode in ("RGBA", "LA", "P"):
            im = im.convert("RGBA")
            bg = Image.new("RGB", im.size, (0, 0, 0))
            bg.paste(im, mask=im.split()[-1])
            im = bg
        im = im.convert("RGB")
        im.thumbnail((186, 100), Image.LANCZOS)
        im.save(out, "JPEG", quality=90, optimize=True, progressive=False, subsampling=2)
        return True
    except ImportError:
        pass
    except Exception:
        return False
    r = subprocess.run(("ffmpeg", "-loglevel", "error", "-y", "-i", src, "-vf",
                        "scale=186:100:force_original_aspect_ratio=decrease:flags=lanczos",
                        "-pix_fmt", "yuvj420p", "-q:v", "2", "-frames:v", "1", "-f", "mjpeg", out))
    return r.returncode == 0 and os.path.exists(out)


def make_covers(roms_dir, covers_dir, force=False):
    """Une jaquette par .gwld, a partir de l'image .png/.jpg que l'utilisateur a posee
    a cote : JPEG baseline 186x100 max, nomme <jeu>.img (format du menu)."""
    os.makedirs(covers_dir, exist_ok=True)
    n_ok = n_img = 0
    missing = []
    files = sorted(os.listdir(roms_dir))
    for fn in files:
        if not fn.lower().endswith(".gwld"):
            continue
        stem = os.path.splitext(fn)[0]
        out = os.path.join(covers_dir, stem + ".img")
        gid = ""
        tp = os.path.join(roms_dir, stem + ".txt")
        if os.path.exists(tp):
            w = open(tp, encoding="utf-8", errors="ignore").read().split()
            gid = w[0] if w else ""
        img = find_cover_image(roms_dir, stem, gid, files)
        if img:
            if image_to_cover(img, out):
                n_ok += 1
                n_img += 1
                print(f"{stem} : cover from {os.path.basename(img)}")
            else:
                print(f"{stem} : could not read {os.path.basename(img)}")
            continue
        missing.append(stem)
    print(f"\n{n_ok} cover(s) written to {covers_dir}")
    if missing:
        print("No picture found for: " + ", ".join(missing))
    print("To use your own picture: put a .png or .jpg named like the game next to the .gwld\n"
          "(e.g. \"Dragon's Lair.png\" or \"lair.png\") and run this again.")



# ===========================================================================
# Scripts Singe integres : depot hypseus_singe_data pose a cote de l'outil
# (dossier "singe_data" ou "hypseus_singe_data*"). A la conversion, un jeu Singe
# reconnu recoit automatiquement son paquet .gwlp (scripts, images, sons...).
# ===========================================================================
SINGE_TOPS = ("00-singe1", "00-singe2", "00-singe2-ports-gungames", "00-singe2-ports-sbc", "00-kimmy", "00-non-qte")
SINGE_SKIP = ("framework", "frameworkkimmy", "00-legacy")
# versions deja validees sur la console (jeux au pistolet : portages "-hd" des paquets MP)
SINGE_PREFER = {
    "crimepatrol": "_unzipped/crime_patrol_mp_rompack/_crimepatrol-hd/singe/crimepatrol-hd",
    "drugwars": "_unzipped/drug_wars_mp_rompack/_drugwars-hd/singe/drugwars-hd",
    "maddog": "_unzipped/maddog_mccree_mp_rompack/_maddog-hd/singe/maddog-hd",
    "maddog2": "_unzipped/maddogii_lost_gold_mp_rompack/_maddog2-hd/singe/maddog2-hd",
    "spacepirates": "_unzipped/space_pirates_mp_rompack/_spacepirates-hd/singe/spacepirates-hd",
    "lbh": "_unzipped/last_bounty_hunter_mp_rompack/_lbh-hd/singe/lbh-hd",
    "johnnyrock": "_unzipped/who_shot_johnny_rock_mp_rompack/_wsjr-hd/singe/wsjr-hd",
    "chantze": "00-singe2/chantze_hd", "platoon": "00-singe2-ports-gungames/platoon",
    "timegal": "00-singe1/timegal", "hayate": "00-singe1/hayate", "starblazers": "00-singe1/starblazers",
}
# jeux a ROM (driver du core) : jamais de paquet Singe meme si une version Singe existe
ROM_KINDS = ("core", "daphne", "mame")
_SINGE_CAT = None


def _snorm(s):
    return re.sub(r"[^a-z0-9]", "", str(s).lower())


def singe_data_dir():
    """Copie locale du depot hypseus_singe_data (a cote de l'outil ou du dossier courant)."""
    here = os.path.dirname(os.path.abspath(__file__))
    for base in (here, os.getcwd()):
        try:
            names = sorted(os.listdir(base))
        except OSError:
            continue
        names.sort(key=lambda n: n.lower() != "singe_data")     # singe_data d'abord
        for name in names:
            p = os.path.join(base, name)
            low = name.lower()
            if os.path.isdir(p) and (low == "singe_data" or low.startswith("hypseus_singe_data")) \
                    and os.path.isdir(os.path.join(p, "00-singe1")):
                return p
    return None


def _ff_video_stems(path):
    """Noms des videos citees par un framefile (sans verifier qu'elles existent) ; [] si ce n'en est pas un."""
    try:
        lines = open(path, encoding="latin1").read().splitlines()
    except OSError:
        return []
    out = []
    for l in lines:
        p = l.strip().split(None, 1)
        if len(p) == 2 and p[0].lstrip("-").isdigit() and p[1].lower().endswith(VIDEO_EXT):
            out.append(_snorm(os.path.splitext(os.path.basename(p[1].replace("\\", "/")))[0]))
    return out


def _main_script(d):
    try:
        fs = [f for f in sorted(os.listdir(d)) if f.lower().endswith(".singe")]
    except OSError:
        return None
    if not fs:
        return None
    base = os.path.basename(os.path.normpath(d)).lower()
    for f in fs:
        if os.path.splitext(f)[0].lower() == base:
            return os.path.join(d, f)
    return os.path.join(d, fs[0])


def _unzip_all(zp, dest):
    """Extrait un zip (et les zips qu'il contient) une seule fois."""
    import zipfile
    mark = os.path.join(dest, ".ok")
    if os.path.isfile(mark):
        return
    os.makedirs(dest, exist_ok=True)
    with zipfile.ZipFile(zp) as z:
        for i in z.infolist():
            low = i.filename.lower()
            if low.endswith(("/",)) or low.endswith(VIDEO_EXT) or low.endswith(".ogg"):
                continue                       # videos : pas utiles au paquet
            z.extract(i, dest)
    for r, ds, fs in os.walk(dest):
        for f in fs:
            if f.lower().endswith(".zip"):
                _unzip_all(os.path.join(r, f), os.path.join(r, "_" + os.path.splitext(f)[0]))
    open(mark, "w").close()


def singe_catalog(log=print):
    """[{name, dir, stems, videos, prio, src}] pour tous les jeux Singe du depot."""
    global _SINGE_CAT
    if _SINGE_CAT is not None:
        return _SINGE_CAT
    cat = []
    root = singe_data_dir()
    if not root:
        _SINGE_CAT = cat
        return cat

    def add(d, prio, extra_ff=()):
        if os.path.basename(d).lower() in SINGE_SKIP:
            return
        sc = _main_script(d)
        if not sc:
            return
        stems, vids, ents = {_snorm(os.path.basename(d))}, set(), []
        ffs = [os.path.join(d, f) for f in os.listdir(d) if f.lower().endswith(".txt")] + list(extra_ff)
        for ff in ffs:
            v = _ff_video_stems(ff)
            if v:
                stems.add(_snorm(os.path.splitext(os.path.basename(ff))[0]))
                vids.update(v)
                ents += [e for e in parse_ff_names(ff) if e not in ents]
        cat.append({"name": os.path.basename(d), "dir": d, "script": sc, "stems": stems, "videos": vids,
                    "ff": ents, "prio": prio, "src": os.path.relpath(d, root)})

    for top in SINGE_TOPS:
        tp = os.path.join(root, top)
        if not os.path.isdir(tp):
            continue
        for g in sorted(os.listdir(tp)):
            gp = os.path.join(tp, g)
            if os.path.isdir(gp) and g.lower() not in SINGE_SKIP:
                add(gp, 0)
    zr = os.path.join(root, "00-zip-roms")
    cache = os.path.join(root, "_unzipped")
    zips = []
    for r, ds, fs in os.walk(zr):
        zips += [os.path.join(r, f) for f in sorted(fs) if f.lower().endswith(".zip")]
    if zips and not os.path.isdir(cache):
        log(f"Singe scripts: first use, unpacking {len(zips)} zipped games (once) ...")
    for zp in zips:
        dest = os.path.join(cache, os.path.relpath(os.path.splitext(zp)[0], zr))
        try:
            _unzip_all(zp, dest)
        except Exception as e:
            log(f"  {os.path.basename(zp)} : {e}")
            continue
        side = [os.path.splitext(zp)[0] + ".txt"]
        side = [s for s in side if os.path.isfile(s)]
        tops = []
        for r, ds, fs in os.walk(dest):
            side += [os.path.join(r, f) for f in fs if f.lower().endswith(".txt")]
            if os.path.basename(os.path.dirname(r)).lower() == "singe" and _main_script(r):
                tops.append(r)
        for d in tops:
            add(d, 1, side)
    _SINGE_CAT = cat
    return cat


# meme jeu, montages video differents : script a prendre selon le nombre d'images de la video source
# meme video sous un autre nom (verifie : wsjr.m2v des paquets MP = johnnyrock.m2v, 60140 images)
VIDEO_ALIASES = {"wsjr.m2v": {"johnnyrock.m2v"}}
SINGE_EDITIONS = {
    "hayate": ((34996, "00-singe2/hayate"), (37435, "00-singe1/hayate")),
    "timegal": ((56432, "00-singe2/timegal"), (65508, "00-singe1/timegal")),
}
_FRAMES = {}


def src_frame_count(videos):
    """Nombre d'images des videos sources (ffprobe), 0 si inconnu."""
    n = 0
    for v in videos:
        k = os.path.normcase(os.path.abspath(v))
        if k not in _FRAMES:
            try:
                r = subprocess.run(("ffprobe", "-v", "error", "-select_streams", "v:0", "-count_packets",
                                    "-show_entries", "stream=nb_read_packets", "-of", "csv=p=0", v),
                                   capture_output=True, text=True)
                _FRAMES[k] = int(r.stdout.split()[0])
            except (OSError, ValueError, IndexError):
                _FRAMES[k] = 0
        if not _FRAMES[k]:
            return 0
        n += _FRAMES[k]
    return n


def local_singe_entry(videos):
    """Scripts Singe livres AVEC la video (zip "singe/<jeu>/..." ou dossier deplie avec <jeu>.singe),
    dans le dossier de la video ou jusqu'a 2 niveaux au-dessus ; entree comme singe_catalog, ou None."""
    dirs = []
    for v in videos:
        d = os.path.dirname(os.path.abspath(v))
        for _ in range(3):
            if d not in dirs:
                dirs.append(d)
            d = os.path.dirname(d)
    for d in dirs:
        try:
            names = sorted(os.listdir(d))
        except OSError:
            continue
        # 1) zip du jeu (paquets Hypseus recents : singe/<jeu>/ + singe/Framework/)
        for f in names:
            if not f.lower().endswith(".zip"):
                continue
            dest = os.path.join(d, "_scripts_" + os.path.splitext(f)[0])
            try:
                _unzip_all(os.path.join(d, f), dest)
            except Exception:
                continue
            for r, ds, fs in os.walk(dest):
                if os.path.basename(os.path.dirname(r)).lower() == "singe" \
                        and os.path.basename(r).lower() not in SINGE_SKIP and _main_script(r):
                    return {"name": os.path.basename(r), "dir": r, "script": _main_script(r), "ff": [],
                            "src": "scripts in " + f}
        # 2) dossier deplie : <jeu>.singe + Script/ ... (le nom du script fixe les chemins "singe/<jeu>/")
        scs = [f for f in names if f.lower().endswith(".singe")]
        if not scs:
            continue
        main = os.path.splitext(scs[0])[0]
        for f in scs:
            if os.path.isdir(os.path.join(d, os.path.splitext(f)[0])) or os.path.isfile(os.path.join(d, os.path.splitext(f)[0] + ".txt")):
                main = os.path.splitext(f)[0]
                break
        if os.path.basename(d).lower() == main.lower():
            gd = d
        else:                                   # copie sous le bon nom (sans les videos)
            gd = os.path.join(d, "_scripts", main)
            if not os.path.isdir(gd):
                shutil.copytree(d, gd, ignore=shutil.ignore_patterns("*.m2v", "*.ogg", "*.mpg", "*.mp4",
                                                                     "_scripts", "_scripts_*"))
        root = os.path.dirname(gd)
        txt = open(_main_script(gd) or os.path.join(gd, scs[0]), encoding="latin1").read()
        if "framework" in txt.lower() and not os.path.isdir(os.path.join(root, "Framework")):
            sd = singe_data_dir()
            fw = os.path.join(sd, "00-singe2", "Framework") if sd else None
            if fw and os.path.isdir(fw):
                shutil.copytree(fw, os.path.join(root, "Framework"))
        return {"name": main, "dir": gd, "script": _main_script(gd), "ff": [], "src": "scripts in " + d}
    return None


def singe_match(gid, stem=None, videos=(), frames=0):
    """Jeu Singe pour un identifiant / nom de framefile / videos ; None sinon. Ordre : version validee
    sur la console (SINGE_PREFER), scripts livres avec la video, montage (SINGE_EDITIONS), depot."""
    ce = catalog_entry(gid) if gid else None
    if ce and ce[4] in ROM_KINDS:
        return None                             # jeu a ROM : driver du core
    cat = singe_catalog()
    keys = [k for k in (_snorm(gid) if gid else "", _snorm(stem) if stem else "") if k]
    if ce:
        keys.append(_snorm(ce[0]))
    if not keys and not videos:
        return None
    def by_src(want):
        return next((e for e in cat if e["src"].replace("\\", "/").lower() == want), None)

    names = {os.path.basename(v).lower() for v in videos}

    def fits(e):
        """les videos de l'utilisateur sont celles du framefile de ce script"""
        if not names or not e.get("ff"):
            return True
        want = set()
        for _, n in e["ff"]:
            b = os.path.basename(n).lower()
            want |= {b} | VIDEO_ALIASES.get(b, set())
        return names <= want

    # 1) montage reconnu au nombre d'images (Time Gal / Hayate : Singe 1 ou Framework)
    for k in keys:
        eds = SINGE_EDITIONS.get(k)
        if not eds:
            continue
        nf = frames or (src_frame_count(videos) if videos else 0)
        best = min(eds, key=lambda x: abs(x[0] - nf)) if nf else None
        if best and abs(best[0] - nf) <= best[0] * 0.03:
            if not best[1].startswith("00-singe1") and videos:
                loc = local_singe_entry(videos)     # scripts livres avec ce montage
                if loc:
                    return loc
            e = by_src(best[1])
            if e:
                return e
    # 2) version validee sur la console, si la video est bien celle qu'elle attend
    for k in keys:
        want = SINGE_PREFER.get(k)
        e = by_src(want) if want else None
        if e and fits(e) and not (k in SINGE_EDITIONS and videos):
            return e
    # 3) scripts livres avec la video
    if videos:
        e = local_singe_entry(videos)
        if e:
            return e
    if not cat:
        return None
    for k in keys:
        hits = [e for e in cat if k in e["stems"]]
        good = [e for e in hits if fits(e)]
        if good or hits:
            return sorted(good or hits, key=lambda e: e["prio"])[0]
    vs = {_snorm(os.path.splitext(os.path.basename(v))[0]) for v in videos}
    if vs:
        best, score = None, 0.0
        for e in cat:
            if not e["videos"]:
                continue
            s = len(vs & e["videos"]) / len(vs | e["videos"])
            if s > score or (s == score and best and e["prio"] < best["prio"]):
                best, score = e, s
        if best and score >= 0.6:
            return best
    return None


def _singe_zip_video(base, dest):
    """Video (+ son .ogg du meme nom) prise dans les zips de singe_data/00-zip-roms ; chemin ou None."""
    import zipfile
    root = singe_data_dir()
    if not root:
        return None
    want = (base.lower(), os.path.splitext(base)[0].lower() + ".ogg")
    for r, ds, fs in os.walk(os.path.join(root, "00-zip-roms")):
        for f in fs:
            if not f.lower().endswith(".zip"):
                continue
            try:
                with zipfile.ZipFile(os.path.join(r, f)) as z:
                    hits = [i for i in z.infolist() if os.path.basename(i.filename).lower() in want]
                    if not any(os.path.basename(i.filename).lower() == want[0] for i in hits):
                        continue
                    os.makedirs(dest, exist_ok=True)
                    for i in hits:
                        with z.open(i) as src, open(os.path.join(dest, os.path.basename(i.filename)), "wb") as dst:
                            shutil.copyfileobj(src, dst)
                    return _find_file(dest, base)
            except (OSError, zipfile.BadZipFile):
                continue
    return None


def read_gwli(path):
    """[(disque, index, nombre, fps_milli)] d'un .gwli."""
    segs = []
    for l in open(path, encoding="utf-8"):
        p = l.split()
        if len(p) == 5 and p[0] == "seg":
            segs.append(tuple(int(x) for x in p[1:]))
    return segs


def complete_singe_clips(gwld, gid, tit):
    """.gwld deja converti : ajoute a la fin les clips que le script Singe utilise mais que la video
    ne contient pas (ex. spacepirates-extra.m2v des paquets MP), et met le .gwli a jour."""
    gwli = os.path.splitext(gwld)[0] + ".gwli"
    if not os.path.isfile(gwli):
        return 0
    e = singe_match(gid, tit)
    if not e or not e.get("ff"):
        return 0
    segs = read_gwli(gwli)
    def covered(d):
        return any(sd <= d < sd + n * f / (OUT_FPS * 1000) for sd, _, n, f in segs)
    todo = [(d, name) for d, name in e["ff"] if d > 0 and not covered(d + 30)]
    if not todo:
        return 0
    added = 0
    for d, name in sorted(todo):
        base = os.path.basename(name)
        src_dir = os.path.join(TMP_DIR, "singe_extra")
        vp = _singe_zip_video(base, src_dir)
        if not vp:
            print(f"   {tit}: {base} (disc frame {d}) needed by the script, not found in singe_data")
            continue
        print(f"Adding to {tit} : {base} at disc frame {d}")
        g = {"notes": [], "errors": {}, "examples": {}}
        tmp = os.path.join(TMP_DIR, "extra.gwld")
        sf = src_fps_milli(vp) or 29970
        df = disc_fps_for(gid, sf)
        _convert([(d, vp)], tmp, tmp + ".txt", tmp + ".gwli", gid, g, [sf], [df])
        nf1, _ = gwld_header(gwld)
        nf2, _ = gwld_header(tmp)
        out = gwld + ".new"
        with open(gwld, "rb") as a, open(tmp, "rb") as b, open(out, "wb") as o:
            a.seek(16); off1 = struct.unpack(f"<{nf1}I", a.read(4 * nf1))
            b.seek(16); off2 = struct.unpack(f"<{nf2}I", b.read(4 * nf2))
            hdr = 16 + 4 * (nf1 + nf2)
            a.seek(0, 2); size1 = a.tell() - (16 + 4 * nf1)
            o.write(struct.pack("<4sIIi", b"GWLD", 1, nf1 + nf2, gwld_header(gwld)[1]))
            o.write(struct.pack(f"<{nf1}I", *[x + 4 * nf2 for x in off1]))
            o.write(struct.pack(f"<{nf2}I", *[x - (16 + 4 * nf2) + hdr + size1 for x in off2]))
            a.seek(16 + 4 * nf1); shutil.copyfileobj(a, o, 1 << 22)
            b.seek(16 + 4 * nf2); shutil.copyfileobj(b, o, 1 << 22)
        # index : le segment qui deborde sur le clip ajoute s'arrete a son debut
        new = []
        for sd, si, n, f in segs:
            if sd < d < sd + n * f / (OUT_FPS * 1000):
                n = int((d - sd) * OUT_FPS * 1000 / f)
            new.append((sd, si, n, f))
        new += [(sd, si + nf1, n, f) for sd, si, n, f in read_gwli(tmp + ".gwli")]
        os.replace(out, gwld)
        write_gwli(gwli, sorted(new), "completed with " + base)
        segs = sorted(new)
        added += 1
        for p in (tmp, tmp + ".txt", tmp + ".gwli"):
            if os.path.exists(p):
                os.remove(p)
    shutil.rmtree(TMP_DIR, ignore_errors=True)
    return added


def singe_extra_clips(gid, stem, cs, g=None):
    """Clips que le script du jeu Singe utilise mais que le framefile de l'utilisateur ne cite pas
    (ex. spacepirates-extra.m2v a l'image 64673 des paquets MP) : pris a cote des videos, sinon
    extraits des zips de singe_data/00-zip-roms. Renvoie cs complete."""
    e = singe_match(gid, stem, [vp for _, vp in cs])
    if not e or not e.get("ff") or not cs:
        return cs
    have = {os.path.basename(vp).lower() for _, vp in cs}
    starts = {d for d, _ in cs}
    vdir = os.path.dirname(cs[-1][1])
    out = list(cs)
    for d, name in e["ff"]:
        base = os.path.basename(name)
        if base.lower() in have or d in starts or d <= max(starts):
            continue
        vp = _find_file(vdir, base) or _singe_zip_video(base, vdir)
        if vp:
            out.append((d, vp))
            have.add(base.lower())
            print(f"   + {base} at disc frame {d} (used by the Singe script)")
            if g is not None:
                g["notes"].append(f"added {base} at disc frame {d} (needed by the Singe script, from {e['src']})")
        elif g is not None:
            g["notes"].append(f"the Singe script also needs {base} at disc frame {d}: not found")
    return sorted(out)


def auto_singe_pack(gid, tit, stem, cs, g=None, gwli_path=None, out_dir=OUT_DIR, force=False):
    """Fabrique <tit>.gwlp si la video convertie est un jeu Singe du depot."""
    frames = 0
    gp = gwli_path or os.path.join(out_dir, tit + ".gwli")
    if not cs and os.path.isfile(gp):
        frames = int(sum(n * f / (OUT_FPS * 1000) for _, _, n, f in read_gwli(gp)))
    e = singe_match(gid, stem, [vp for _, vp in cs] if cs else (), frames)
    if not e:
        return None
    out = os.path.join(out_dir, tit + ".gwlp")
    if os.path.exists(out) and not force:
        if g is not None:
            g["notes"].append("Singe pack already present: " + out)
        return out
    gwli = None
    for p in ([gwli_path] if gwli_path else []) + [os.path.join(out_dir, tit + ".gwli")]:
        if p and os.path.isfile(p):
            gwli = open(p, encoding="utf-8").read()
            break
    # jeux en plusieurs parties (Captain Power cpower1-4/gh, Video Driver...) : un script par partie,
    # du meme nom que le framefile -> chaque partie a son propre paquet
    if stem and e.get("dir"):
        for st in (stem, stem.split(" - ")[-1]):          # --singe-auto : titre "Jeu - Titre de la partie"
            sp = next((os.path.join(r, f) for r, _, fs in os.walk(e["dir"]) for f in fs
                       if f.lower() == st.lower() + ".singe"), None)
            if not sp and " - " in stem:
                sub = stem.split(" - ", 1)[1].lower()
                sp = next((os.path.join(r, f) for r, _, fs in os.walk(e["dir"]) for f in fs
                           if f.lower().endswith(".singe") and re.search(
                               rb'singeSetGameName\(\s*"[^"]*' + re.escape(sub.encode("latin1")) + rb'"',
                               open(os.path.join(r, f), "rb").read().lower())), None)
            if sp:
                e = dict(e, script=sp)
                break
    print(f"Singe pack : {tit} <- {e['src']}" + (f" ({os.path.basename(e['script'])})" if e.get("script") else ""))
    lines = []
    try:
        res = pack_singe(e["dir"], tit, out_dir, gwli, e["script"], log=lambda s: lines.append(s))
    except Exception as ex:
        if g is not None:
            g["notes"].append(f"Singe pack FAILED ({e['src']}): {ex}")
        print(f"   {RED}Singe pack FAILED{RST} : {ex}")
        return None
    if g is not None:
        g["notes"].append(f"Singe pack made from {e['src']} -> {os.path.basename(res)}")
    print("   " + (lines[-1] if lines else "OK"))
    return res


def run_singe_auto(d, force=False):
    """--singe-auto : paquets .gwlp manquants pour les .gwld deja convertis d'un dossier."""
    os.makedirs(OUT_DIR, exist_ok=True)
    if not singe_data_dir():
        print("No hypseus_singe_data folder found next to gwld_tool.py (name it singe_data).")
        return
    n = 0
    for fn in sorted(os.listdir(d)):
        if not fn.lower().endswith(".gwld"):
            continue
        tit = os.path.splitext(fn)[0]
        tp = os.path.join(d, tit + ".txt")
        gid = open(tp, encoding="utf-8", errors="ignore").read().strip() if os.path.isfile(tp) else tit
        if os.path.getsize(os.path.join(d, fn)) > 4096:          # pas les petits .gwld "lien"
            complete_singe_clips(os.path.join(d, fn), gid, tit)
        if not force and (os.path.isfile(os.path.join(d, tit + ".gwlp")) or os.path.isfile(os.path.join(OUT_DIR, tit + ".gwlp"))):
            continue
        if auto_singe_pack(gid, tit, tit, None, gwli_path=os.path.join(d, tit + ".gwli"), force=force):
            n += 1
    print(f"\n{n} Singe pack(s) written to {OUT_DIR}\\ : copy them next to their .gwld on the SD card.")


# ===========================================================================
# Doublages (voix francaises, quebecoises...) : dossiers de .ogg par clip, au nom des clips de la
# version CD-ROM / DVD (a_intro.ogg, b_astart.ogg ... : framefiles 00-singe1 de singe_data).
# Le son du .gwld deja converti est remplace a l'endroit de chaque clip (place verifiee par
# correlation avec le son d'origine : musique et bruitages communs) -> "<Titre> (FR).gwld".
# ===========================================================================
VOICE_LANGS = (("canad", "FR-CA"), ("quebec", "FR-CA"), ("francais", "FR"), ("french", "FR"), ("_fr", "FR"),
               ("espanol", "ES"), ("spanish", "ES"), ("deutsch", "DE"), ("german", "DE"), ("ital", "IT"))


def voice_lang(folder):
    low = os.path.basename(os.path.normpath(folder)).lower() + "_"
    for k, tag in VOICE_LANGS:
        if k in low or (k == "_fr" and re.search(r"[ _\-]fr[ _\-]", low)):
            return tag
    return "VO2"


def voice_folders(root):
    """Dossiers ne contenant que des .ogg (au moins 3) sous root."""
    out = []
    for r, ds, fs in os.walk(root):
        oggs = [f for f in fs if f.lower().endswith(".ogg")]
        if len(oggs) >= 3 and not any(f.lower().endswith(VIDEO_EXT) for f in fs):
            out.append(r)
    return out


def _clip_framefiles():
    """{id: {nom de clip sans extension: image disque}} d'apres les framefiles a clips de singe_data."""
    res = {}
    root = singe_data_dir()
    if not root:
        return res
    for top in ("00-singe1",):
        tp = os.path.join(root, top)
        if not os.path.isdir(tp):
            continue
        for g in os.listdir(tp):
            ff = os.path.join(tp, g, g + ".txt")
            if not os.path.isfile(ff):
                continue
            m = {}
            for l in open(ff, encoding="latin1").read().splitlines():
                p = l.strip().split(None, 1)
                if len(p) == 2 and p[0].lstrip("-").isdigit() and p[1].lower().endswith(VIDEO_EXT):
                    m[os.path.splitext(os.path.basename(p[1].replace("\\", "/")))[0].lower()] = int(p[0])
            if len(m) > 3:
                res[g.lower()] = m
    return res


def voice_game(folder):
    """(id, clips {nom: image}) du jeu d'un dossier de voix : par les noms des .ogg, sinon par le nom du dossier."""
    names = {os.path.splitext(f)[0].lower() for f in os.listdir(folder) if f.lower().endswith(".ogg")}
    best, score = None, 0.0
    for gid, m in _clip_framefiles().items():
        s = len(names & set(m)) / max(1, len(names))
        if s > score:
            best, score = gid, s
    fname = re.sub(r"(?i)(?:[ _\-]*(?:francais|french|canadien|quebec(?:ois)?|fr|ca|vf|voix|voices?|[0-9]))*$", "",
                   os.path.basename(os.path.normpath(folder)))
    hit = known_norm(fname)
    if best and score >= 0.5:
        if not hit or hit[0] == best or (catalog_entry(best) and catalog_entry(best)[0] == hit[0]):
            return best, _clip_framefiles()[best]
    if hit:
        return hit[0], _clip_framefiles().get(hit[0], {})
    return None, {}


def _gwld_pcm(path):
    """(offsets des images, son mono int16 complet) d'un .gwld."""
    import numpy as np
    nf, _ = gwld_header(path)
    with open(path, "rb") as f:
        f.seek(16)
        offs = struct.unpack(f"<{nf}I", f.read(4 * nf))
        pcm = np.zeros(nf * SMP, np.int16)
        for i, o in enumerate(offs):
            f.seek(o)
            n = struct.unpack("<I", f.read(4))[0]
            f.seek(n, 1)
            pcm[i * SMP:(i + 1) * SMP] = np.frombuffer(f.read(SMP * 2), np.int16)
    return offs, pcm


def _ncc_unused(a, b):
    import numpy as np
    a = a.astype(np.float64); b = b.astype(np.float64)
    a -= a.mean(); b -= b.mean()
    d = np.sqrt((a * a).sum() * (b * b).sum())
    return float((a * b).sum() / d) if d > 0 else 0.0


VOICE_D = 110                                   # enveloppe : 1 point toutes les 5 ms


def _env(x):
    import numpy as np
    D = VOICE_D
    return np.abs(x[: len(x) // D * D].astype(np.float32)).reshape(-1, D).mean(1)


def _env_search(E, ce, lo, hi):
    """(position, score) de la meilleure correlation de l'enveloppe ce dans E[lo:hi] (indices d'enveloppe)."""
    import numpy as np
    lo = max(0, lo); hi = min(len(E) - len(ce), hi)
    if hi < lo or len(ce) < 20 or ce.std() == 0:
        return None, 0.0
    seg = E[lo: hi + len(ce)].astype(np.float64)
    c = (ce - ce.mean()).astype(np.float64)
    n = 1 << int(np.ceil(np.log2(len(seg) + len(c))))
    num = np.fft.irfft(np.fft.rfft(seg, n) * np.conj(np.fft.rfft(c, n)), n)[: len(seg) - len(c) + 1]
    cs = np.concatenate(([0.0], np.cumsum(seg))); cs2 = np.concatenate(([0.0], np.cumsum(seg * seg)))
    L = len(c)
    sm = cs[L:] - cs[:-L]; sv = cs2[L:] - cs2[:-L] - sm * sm / L
    r = num / np.sqrt(np.maximum(sv, 1e-9) * (c * c).sum())
    k = int(np.argmax(r))
    return lo + k, float(r[k])


def _env_peaks(E, ce, k=8):
    """Les k meilleures positions (indices d'enveloppe, score) de ce dans E, espacees d'au moins len(ce)/2."""
    import numpy as np
    if len(ce) < 20 or ce.std() == 0 or len(E) <= len(ce):
        return []
    seg = E.astype(np.float64)
    c = (ce - ce.mean()).astype(np.float64)
    n = 1 << int(np.ceil(np.log2(len(seg) + len(c))))
    num = np.fft.irfft(np.fft.rfft(seg, n) * np.conj(np.fft.rfft(c, n)), n)[: len(seg) - len(c) + 1]
    cs = np.concatenate(([0.0], np.cumsum(seg))); cs2 = np.concatenate(([0.0], np.cumsum(seg * seg)))
    L = len(c)
    sm = cs[L:] - cs[:-L]; sv = cs2[L:] - cs2[:-L] - sm * sm / L
    r = num / np.sqrt(np.maximum(sv, 1e-9) * (c * c).sum())
    out = []
    for _ in range(k):
        i = int(np.argmax(r))
        if r[i] < 0.3:
            break
        out.append((i, float(r[i])))
        r[max(0, i - L // 2): i + L // 2 + 1] = -1
    return out


def apply_voices(folder, gwld, out_dir=None, log=print, peers=()):
    """Ecrit '<titre> (LANGUE).gwld' (+ .gwli/.gwlp/.txt copies) avec le son du dossier de voix.
    Place de chaque clip : framefile CD-ROM (00-singe1) puis correlation des enveloppes avec le son
    d'origine (musique / bruitages communs) ; un clip qu'on ne sait pas placer surement reste d'origine."""
    import numpy as np
    gid, clips = voice_game(folder)
    tag = voice_lang(folder)
    base = os.path.splitext(gwld)[0]
    tit = os.path.basename(base)
    out_dir = out_dir or os.path.dirname(os.path.abspath(gwld))
    out = os.path.join(out_dir, f"{tit} ({tag}).gwld")
    segs = read_gwli(base + ".gwli") if os.path.isfile(base + ".gwli") else []
    # index a 59,94 dont les segments font en fait 29,97 (comme la correction du core au chargement)
    fixed = []
    for k, (sd, si, n, f) in enumerate(segs):
        if f == 59940 and k + 1 < len(segs):
            gap = segs[k + 1][0] - sd
            if abs(gap - n * 29.97 / OUT_FPS) < abs(gap - n * 59.94 / OUT_FPS):
                f = 29970
        elif f == 59940 and fixed and fixed[-1][3] == 29970:
            f = 29970
        fixed.append((sd, si, n, f))
    segs = fixed
    log(f"Voices {os.path.basename(folder)} -> {os.path.basename(out)}  (game {gid}, {len(clips)} known clips)")
    os.makedirs(TMP_DIR, exist_ok=True)
    offs, pcm = _gwld_pcm(gwld)
    E = _env(pcm)
    D = VOICE_D
    starts = sorted(clips.values())
    seg_starts = {sd for sd, _, _, _ in segs}

    def disc_to_sample(d):
        best = None                              # dernier segment commencant avant d (bords arrondis)
        for sd, si, n, f in segs:
            if sd <= d < sd + n * f / (OUT_FPS * 1000) + 1 and (best is None or sd >= best[0]):
                best = (sd, si, n, f)
        if best is None:
            return None
        sd, si, n, f = best
        return int((si + (d - sd) * OUT_FPS * 1000 / f) * SMP)

    def seg_end(pos):
        for sd, si, n, f in segs:
            if si * SMP <= pos < (si + n) * SMP:
                return (si + n) * SMP
        return len(pcm)

    g = {"notes": [], "errors": {}, "examples": {}}
    items = []
    for fn in sorted(os.listdir(folder)):
        if not fn.lower().endswith(".ogg"):
            continue
        name = os.path.splitext(fn)[0].lower()
        raw, _ = decode_mono(os.path.join(folder, fn), g, fn)
        clip = np.frombuffer(raw, np.int16)
        if len(clip) < SR // 4:
            continue
        d = clips.get(name)
        guess = disc_to_sample(d) if d is not None else None
        exact = d is not None and d in seg_starts          # .gwld fait des memes clips : place exacte
        ce = _env(clip[: 30 * SR])
        if exact:
            pos, sc = _env_search(E, ce, guess // D - 20, guess // D + 20)
            item = dict(fn=fn, d=d, clip=clip, guess=guess, pos=guess, score=sc, how="clip")
        elif guess is not None:
            pos, sc = _env_search(E, ce, guess // D - 3 * SR // D, guess // D + 3 * SR // D)
            item = dict(fn=fn, d=d, clip=clip, guess=guess, pos=None if pos is None else pos * D, score=sc, how="near")
        else:
            pk = [(p * D, sc) for p, sc in _env_peaks(E, ce)]
            # meme clip dans une autre langue (dossier voisin) : ses meilleures places confirment les notres
            pp = []
            for pf in peers:
                q = os.path.join(pf, fn)
                if os.path.isfile(q):
                    praw, _ = decode_mono(q, g, fn)
                    pp += [p * D for p, sc in _env_peaks(E, _env(np.frombuffer(praw, np.int16)[: 30 * SR])) if sc >= 0.4]
            conf = [(p, sc) for p, sc in pk if any(abs(p - x) <= SR * 3 // 10 for x in pp)]
            pos, sc = pk[0] if pk else (None, 0.0)
            item = dict(fn=fn, d=d, clip=clip, guess=None, pos=pos, score=sc, how="search", peaks=pk, conf=conf)
        items.append(item)
    # decalage framefile -> video, appris des clips surs, pour les clips faibles (dialogue seul)
    strong = sorted((it["d"], it["pos"] - it["guess"]) for it in items
                    if it["how"] == "near" and it["pos"] is not None and it["score"] >= 0.6)
    placed, skipped = [], []
    for it in items:
        if it["how"] == "near" and it["score"] < 0.6:
            lo = [o for dd, o in strong if dd <= it["d"]][-1:]
            hi = [o for dd, o in strong if dd >= it["d"]][:1]
            if lo and hi and abs(lo[0] - hi[0]) <= SR // 4:
                it["pos"] = it["guess"] + (lo[0] + hi[0]) // 2
                it["how"] = "interp"
                placed.append(it)
                continue
            # montage different a cet endroit (ex. duels de la version 2 joueurs) : recherche entre
            # les deux clips surs voisins
            a = max([dd for dd, o in strong if dd <= it["d"]] or [0])
            b = min([dd for dd, o in strong if dd >= it["d"]] or [10 ** 7])
            pa = disc_to_sample(a) or 0
            pb = disc_to_sample(b) or len(pcm)
            pos, sc = _env_search(E, _env(it["clip"][: 30 * SR]), pa // D, pb // D)
            if pos is not None and sc >= 0.75:            # duels : clips tres semblables entre eux
                it.update(pos=pos * D, score=sc, how="region", d=None)
            else:
                skipped.append(f"{it['fn']} (match {it['score']:.2f}, video differs here?)")
                continue
        if it["how"] == "search":
            continue                                   # voir plus bas
        placed.append(it)
    # clips cherches dans toute la video (pas de framefile) : surs d'abord (>= 0.6, sans chevaucher un
    # clip deja place), puis ceux qui s'enchainent exactement (+/- 0,2 s) avant/apres un clip place
    # (videos faites de clips mis bout a bout, ex. Mad Dog HD)
    srch = [it for it in items if it["how"] == "search" and it["pos"] is not None]

    def fits_at(it, pos):
        L = len(it["clip"])
        if seg_end(pos) - pos < 0.95 * L:
            return False
        return all(pos + L <= q["pos"] + SR * 3 // 10 or pos >= q["pos"] + len(q["clip"]) - SR * 3 // 10 for q in placed)

    for it in sorted(srch, key=lambda x: -x["score"]):
        if it["score"] >= 0.75 and fits_at(it, it["pos"]):
            placed.append(it)
            continue
        for p, sc in it["conf"]:                       # confirme par l'autre langue
            if sc >= 0.45 and fits_at(it, p):
                it.update(pos=p, score=sc, how="both")
                placed.append(it)
                break
    tol = SR * 15 // 100
    changed = True
    while changed:
        changed = False
        for it in srch:
            if it in placed:
                continue
            for pos, sc in it["peaks"]:
                L = len(it["clip"])
                if any(abs(pos - (q["pos"] + len(q["clip"]))) <= tol or abs(pos + L - q["pos"]) <= tol for q in placed)                         and fits_at(it, pos):
                    it.update(pos=pos, score=sc, how="chain")
                    placed.append(it)
                    changed = True
                    break
    # coherence : un clip cherche n'est garde que s'il est long et sur, ou colle exactement (+/- 0,25 s) a un
    # clip voisin garde (les clips courts semblables - morts, bouteilles - se confondent sinon)
    keep_tol = SR * 15 // 100
    while True:
        drop = []
        for it in placed:
            if it["how"] not in ("search", "both", "chain"):
                continue
            if len(it["clip"]) >= 30 * SR and it["score"] >= 0.6:
                continue
            e = it["pos"] + len(it["clip"])
            if not any(q is not it and (abs(q["pos"] - e) <= keep_tol or abs(q["pos"] + len(q["clip"]) - it["pos"]) <= keep_tol)
                       for q in placed):
                drop.append(it)
        if not drop:
            break
        placed = [q for q in placed if q not in drop]
    for it in srch:
        if it not in placed:
            skipped.append(f"{it['fn']} (not found, best match {it['score']:.2f})")
    new = pcm.copy()
    for it in sorted(placed, key=lambda x: x["pos"]):
        pos, clip = it["pos"], it["clip"]
        L = min(len(clip), seg_end(pos) - pos, len(new) - pos)
        if it["d"] is not None:
            nxt = [s for s in starts if s > it["d"]]
            e = disc_to_sample(nxt[0]) if nxt else None
            if e is not None and it["guess"] is not None and e > it["guess"]:
                L = min(L, e - it["guess"])
        o = pcm[pos:pos + L].astype(np.float32)
        c = clip[:L].astype(np.float32)
        gain = float(np.clip(np.sqrt((o * o).mean() / max((c * c).mean(), 1.0)), 0.25, 4.0)) if L > SR else 1.0
        new[pos:pos + L] = np.clip(c * gain, -32768, 32767).astype(np.int16)
        log(f"   {it['fn']:26s} at {pos / SMP / OUT_FPS:8.2f} s  {L / SR:6.1f} s  match {it['score']:.2f}  {it['how']}")
    for b in skipped:
        log("   NOT PLACED (original sound kept): " + b)
    if not placed:
        log("   nothing placed: no file written")
        return None
    shutil.copyfile(gwld, out + ".tmp")
    with open(out + ".tmp", "r+b") as f:
        changed = np.nonzero((new != pcm).reshape(-1, SMP).any(1))[0]
        for i in changed:
            f.seek(offs[i])
            n = struct.unpack("<I", f.read(4))[0]
            f.seek(n, 1)
            f.write(new[i * SMP:(i + 1) * SMP].tobytes())
    os.replace(out + ".tmp", out)
    for ext in (".gwli", ".gwlp", ".txt"):
        if os.path.isfile(base + ext):
            shutil.copyfile(base + ext, os.path.join(out_dir, f"{tit} ({tag}){ext}"))
    shutil.rmtree(TMP_DIR, ignore_errors=True)
    log(f"   {len(placed)} clip(s) placed, {len(skipped)} kept original -> {out}")
    return out


def run_voices(src, gwld_dir):
    """--voices <dossier(s) de voix> <dossier des .gwld> : une version doublee par dossier de voix."""
    for vf in voice_folders(src):
        gid, _ = voice_game(vf)
        if not gid:
            print(f"{vf}: game not recognised (name the folder after the game)")
            continue
        cands = []
        for fn in sorted(os.listdir(gwld_dir)):
            if fn.lower().endswith(".gwld") and "(" not in fn:
                tp = os.path.join(gwld_dir, os.path.splitext(fn)[0] + ".txt")
                t = open(tp, encoding="utf-8", errors="ignore").read().strip().lower() if os.path.isfile(tp) else ""
                ce = catalog_entry(t)
                if t == gid or (ce and ce[0] == gid):
                    cands.append(os.path.join(gwld_dir, fn))
        if not cands:
            print(f"{vf}: no converted .gwld of '{gid}' in {gwld_dir}")
            continue
        peers = [o for o in voice_folders(src) if o != vf and voice_game(o)[0] == gid]
        apply_voices(vf, cands[0], OUT_DIR, peers=peers)


if __name__ == "__main__":
    if "--singe" in sys.argv:
        def opt(name, default=None):
            return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else default
        gdir = opt("--singe")
        title = opt("--title", os.path.basename(os.path.normpath(gdir)))
        gwld = opt("--gwld")
        script = opt("--script")
        if script and not os.path.isabs(script):
            script = os.path.join(gdir, script)
        gwli = None
        for cand in ([os.path.splitext(gwld)[0] + ".gwli"] if gwld else []) + [os.path.join(OUT_DIR, title + ".gwli")]:
            if os.path.isfile(cand):
                gwli = open(cand, encoding="utf-8").read(); print("Index repris :", cand); break
        if gwli is None:
            print("Pas de .gwli trouve : le core supposera 1 image disque = 1 image (cree-le avec --cadence).")
        os.makedirs(OUT_DIR, exist_ok=True)
        print("Paquet Singe :", title)
        pack_singe(gdir, title, OUT_DIR, gwli, script)
    elif "--voices" in sys.argv:
        i = sys.argv.index("--voices")
        os.makedirs(OUT_DIR, exist_ok=True)
        run_voices(sys.argv[i + 1], sys.argv[i + 2] if len(sys.argv) > i + 2 else OUT_DIR)
    elif "--singe-auto" in sys.argv:
        args = [a for a in sys.argv[1:] if not a.startswith("--")]
        run_singe_auto(args[0] if args else OUT_DIR, "--force" in sys.argv)
    elif "--cadence" in sys.argv:
        args = [a for a in sys.argv[1:] if not a.startswith("--")]
        if not args:
            raise SystemExit(__doc__)
        run_cadence(args[0], "--force" in sys.argv)
    elif "-h" in sys.argv or "--help" in sys.argv:
        print(__doc__)
    elif "--list" in sys.argv:
        print_catalog()
    elif "--link" in sys.argv:
        args = [a for a in sys.argv[1:] if not a.startswith("--")]
        if len(args) != 3:
            raise SystemExit('usage : python gwld_tool.py --link "Nouveau jeu.gwld" "Video existante.gwld" identifiant')
        make_link(args[0], args[1], args[2])
    elif "--extract" in sys.argv:
        args = [a for a in sys.argv[1:] if not a.startswith("--")]
        if not args:
            raise SystemExit('usage : python gwld_tool.py --extract "Video.gwld" [debut en secondes] [duree en secondes]')
        try:
            extract_gwld(args[0], float(args[1]) if len(args) > 1 else 0.0, float(args[2]) if len(args) > 2 else 120.0)
        finally:
            if os.name == "nt" and sys.stdin and sys.stdin.isatty() and "--yes" not in sys.argv:
                try:
                    input("\nAppuie sur Entree pour fermer...")
                except EOFError:
                    pass
    elif "--fix" in sys.argv:
        args = [a for a in sys.argv[1:] if not a.startswith("--")]
        run_fix(args[0] if args else os.getcwd())
        if os.name == "nt" and sys.stdin and sys.stdin.isatty():
            try:
                input("\nAppuie sur Entree pour fermer...")
            except EOFError:
                pass
    elif "--covers" in sys.argv:
        args = [a for a in sys.argv[1:] if not a.startswith("--")]
        if not args:
            raise SystemExit("usage : python gwld_tool.py --covers <SD>\\roms\\laserdisc [<SD>\\covers\\laserdisc]")
        rd = args[0]
        cd = args[1] if len(args) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(rd))),
                                                         "covers", "laserdisc")
        make_covers(rd, cd, "--force" in sys.argv)
    else:
        try:
            run_convert()
        finally:
            # lance par double-clic : la fenetre reste ouverte pour lire le bilan
            if os.name == "nt" and sys.stdin and sys.stdin.isatty() and "--yes" not in sys.argv:
                try:
                    input("\nAppuie sur Entree pour fermer...")
                except EOFError:
                    pass
