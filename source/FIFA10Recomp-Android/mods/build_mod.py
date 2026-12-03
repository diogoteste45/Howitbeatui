"""Builds the PlayStation conversion mod for FIFA 10 into mods/out (an overlay folder that the
runtime reads ahead of the game data: run.ps1 passes --mod_data_root=mods/out).

  python mods/build_mod.py [--data "<game data root>"] [--ps3 "<FIFA 10 PS3 folder>"] [--out <dir>]

--ps3: your FIFA 10 PS3 copy (its PS3_GAME/USRDIR folder, or a folder above it): EA's PlayStation
button art and the PS3 tutorial videos come from it. Without it the PlayStation buttons are drawn
by make_buttons.py and the tutorial videos stay the Xbox 360 ones. The launcher of an installed
FIFA 10 PC runs this with its own Python on first start (--out <install>/mods).

Text: data/loc/locale.big -> every language database gets the replacements in TEXT_RULES.
The original game files are only read, never written.
"""
import argparse
import filecmp
import io
import os
import re
import shutil
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
sys.path.insert(0, HERE)
from PIL import Image, ImageDraw  # noqa: E402
import big4  # noqa: E402
import make_buttons  # noqa: E402
import refpack  # noqa: E402
import xpr_tex  # noqa: E402
from t3db_loc import LocDb  # noqa: E402

DEFAULT_DATA = r"G:\FIFA Soccer 10 (USA) (En,Fr,Es)\FIFA Soccer 10 Extracted Files\FIFA Soccer 10 (USA) (En,Fr,Es)"
OUT = os.path.join(HERE, "out")
WORK = os.path.join(HERE, "work")
REPORTS = HERE   # the text-change reports (--work: there instead)

# Online sign-in messages: on PC the only service is the EA servers (this project's server), so "signed
# in to Xbox LIVE and the EA servers" names just the EA servers ("You must be signed in to the EA servers
# in order to access the online features of this title."), in every language of the USA and European
# discs, before the rules below would make Xbox LIVE "PlayStation Network".
_SIGNIN_RULES = [(p.encode("utf-8"), r.encode("utf-8")) for p, r in [
    (r"XBox", "Xbox"),   # (a German subtitle's spelling, for all the rules)
    # eng: "... to Xbox LIVE and the EA Servers", "signed in to Xbox LIVE in order to connect to the EA servers",
    # "lost your connection to Xbox LIVE and thus lost your connection to the EA Servers"
    (r"Xbox LIVE and (the EA [Ss]ervers)", r"\1"),
    (r"signed in to Xbox LIVE in order to connect to (the EA [Ss]ervers)", r"signed in to \1"),
    (r"connection to Xbox LIVE and thus lost your connection to (the EA [Ss]ervers)", r"connection to \1"),
    # fre: "à Xbox LIVE et aux serveurs EA", "à Xbox LIVE pour accéder aux serveurs EA", "de Xbox LIVE et donc des serveurs EA"
    (r"à Xbox LIVE (?:et|pour accéder) (aux serveurs EA)", r"\1"),
    (r"de Xbox LIVE et donc (des serveurs EA)", r"\1"),
    # spa (es/mx): "en Xbox LIVE y en los servidores de EA", "a Xbox LIVE y a los Servidores EA",
    # "en Xbox LIVE para conectarte a los Servidores de EA"
    (r"\b(en|a) Xbox LIVE (?:y|para conectar(?:te|se) a) (?:en |a )?(los [Ss]ervidores)", r"\1 \2"),
    # ger: "bei Xbox LIVE und den EA-Servern", "bei Xbox LIVE angemeldet und mit den EA-Servern verbunden"
    (r"bei Xbox LIVE und (den EA-Servern)", r"bei \1"),
    (r"bei Xbox LIVE angemeldet und (mit den EA-Servern verbunden)", r"\1"),
    # ita: "a Xbox LIVE e ai server EA", "a Xbox LIVE per connetterti ai server EA"
    (r"\ba Xbox LIVE (?:e|per connetterti) (ai server EA)", r"\1"),
    # pol: "do usługi / w usłudze Xbox LIVE i na serwerach EA", "zarówno do usługi Xbox LIVE, jak i serwerów EA"
    (r"(?:do usługi|w usłudze) Xbox LIVE i (na serwerach EA)", r"\1"),
    (r"zarówno do usługi Xbox LIVE, jak i (serwerów EA)", r"do \1"),
    # rus: "войти в Xbox LIVE и на сервер EA", "к службе Xbox LIVE и серверам EA", "с Xbox LIVE и сервером EA"
    (r"в Xbox LIVE и (на сервер EA)", r"\1"),
    (r"к службе Xbox LIVE и (серверам EA)", r"к \1"),
    (r"с Xbox LIVE и (сервером EA)", r"с \1"),
    # cze: "k Xbox LIVE a serverům EA" / "k Xbox LIVE a EA serverům"
    (r"k Xbox LIVE a (serverům EA|EA serverům)", r"k \1"),
    # hun: "az Xbox LIVE szolgáltatásba / hálózatába és az EA szerverekre"
    (r"\baz? Xbox LIVE (?:szolgáltatásba|hálózatába) és (az EA szerverekre)", r"\1"),
]]

# (regex, replacement) on the raw UTF-8 bytes of every string, applied in order.
TEXT_RULES = _SIGNIN_RULES + [
    # Xbox LIVE Marketplace (eng / fre "MarchÃƒÂ© Xbox LIVE" / spa "Bazar Xbox LIVE") -> PlayStation Store
    (rb"Xbox LIVE Marketplace", b"PlayStation Store"),
    (rb"(?:au )?March\xc3\xa9 Xbox LIVE", b"PlayStation Store"),
    (rb"Bazar Xbox LIVE", b"PlayStation Store"),
    # The service name itself. In front of another name it becomes "Online" ("ONLINE SETTINGS",
    # "Online Head to Head Match", "My Online Career"); menu labels that are only the service name
    # are "ONLINE GAME MODES" (STRING_EDITS); in sentences ("signed in to ...") it is the PlayStation Network.
    (rb"\ba Xbox (?:LIVE|Live)(?= [A-Z])", b"an Online", {"eng_us"}),
    (rb"XBOX LIVE(?= [A-Z])", b"ONLINE"),
    (rb"Xbox (?:LIVE|Live)(?= [A-Z])", b"Online"),
    (rb"XBOX LIVE", b"PLAYSTATION NETWORK"),
    (rb"Xbox (?:LIVE|Live)", b"PlayStation Network"),
]
_SP = rb"(?:\x20|\xc2\xa0|\xa0)"          # some strings use a non-breaking space in "Xbox 360"
_X360 = rb"(?:Xbox|XBOX)" + _SP + rb"360"
TEXT_RULES += [
    # Controller. Numbered pads ("Xbox 360 Controller 2", "Manette Xbox 360 %1d") -> "Controller 2"
    (_X360 + _SP + rb"(Controller|CONTROLLER|controller)" + _SP + rb"(\d|%1d)", rb"\1 \2"),
    (rb"(Manette|manette|Mando|mando)" + _SP + _X360 + _SP + rb"(\d|%1d)", rb"\1 \2"),
    # any other "Xbox 360 Controller" is just a controller (the HUD can show either button style):
    # "XBOX 360 CONTROLLER SETTINGS" -> "CONTROLLER SETTINGS", "an Xbox 360 Controller" -> "a Controller"
    (rb"\b([Aa])n" + _SP + rb"(?=" + _X360 + _SP + rb"(?:Controller|controller))", rb"\1 ", {"eng_us"}),
    (rb"XBOX" + _SP + rb"360" + _SP + rb"CONTROLLER", b"CONTROLLER"),
    (_X360 + _SP + rb"(Controller|CONTROLLER|controller)", rb"\1"),   # also "Xbox 360 CONTROLLER SETUP"
    (rb"(MANETTES?|[Mm]anettes?|MANDOS?|[Mm]andos?|CONTROLES?|[Cc]ontroles?)" + _SP + rb"(?:" + _X360 + rb"|XBOX" + _SP + rb"360)",
     rb"\1"),
    # Console
    # ("Please don't turn off your system": no console named, on PC)
    # (a rule with a set of languages applies to those only: Italian says "la console Xbox 360" too)
    (_X360 + _SP + rb"console", b"system", {"eng_us"}),
    (rb"(?:la |une |votre |sa |cette )?console" + _SP + _X360, b"le syst\xc3\xa8me", {"fre_fr"}),
    (rb"\b(la|La|tu|Tu|una|esta|su)" + _SP + rb"(?:Consola|consola)" + _SP + _X360, rb"\1 consola", {"spa_mx", "spa_es"}),
    (rb"(Consola|consola)" + _SP + _X360, rb"\1", {"spa_mx", "spa_es"}),
] + [(p.encode("utf-8").replace(b" ", _SP), r.encode("utf-8"), langs) for p, r, langs in [
    # ... and in the European discs' other languages: the console and its controller without the name
    (r"(console|[Cc]ontroller wireless) Xbox 360", r"\1", {"ita_it"}),
    (r"Xbox 360[ -](Konsole)", r"\1", {"ger_de"}),
    (r"(konsoli|konsolę|konsola|KONSOLI) (?:Xbox|XBOX) 360", r"\1", {"pol_pl"}),
    (r"(консоль|консоли|консолью|геймпад|геймпада|геймпаду|геймпадов|Геймпад|ГЕЙМПАДА) (?:Xbox|XBOX) 360", r"\1", {"rus_ru"}),
    (r"(ovladače|ovladač|ovladači|OVLADAČE|Ovladač|modul) pro (?:Xbox|XBOX) 360", r"\1", {"cze_cz"}),
    (r"(konzoli|konzole) Xbox 360", r"\1", {"cze_cz"}),
    (r"az (?:Xbox|XBOX) 360 (konzol|vezérlő)", r"a \1", {"hun_hu"}),
    (r"(?:Xbox|XBOX) 360 (konzol|vezérlő|VEZÉRLŐ)", r"\1", {"hun_hu"}),
]] + [
    # Guide / Dashboard -> XMB
    (rb"Xbox" + _SP + rb"(?:Guide|Dashboard)", b"XMB"),
    (rb"(?:[Gg]u(?:\xc3\xad|\xed)a|[Ii]nterfaz|[Ii]nterface)" + _SP + rb"Xbox", b"XMB"),
] + [(p.encode("utf-8"), r.encode("utf-8")) for p, r in [
    # ... in the European discs' languages: the Guide, the Dashboard and the console's settings
    (r"(?:przewodnik(?:a|iem|u)?|interfejs(?:ie|u)? główn(?:ym|ego|y)) konsoli Xbox", "XMB"),   # pol
    (r"панел(?:и|ь|ью) управления Xbox", "XMB"),                                                  # rus
    (r"Xbox[ -]Steuerung", "XMB"),                                                                # ger
    (r"guida Xbox", "XMB"),                                                                       # ita
    (r"(?:průvodc(?:e|i|ů)|ovládacím centru|ovládacího centra|ovládací centrum) Xbox", "XMB"),   # cze
    (r"az Xbox (?:Ú|ú)tmutató gombot", "a PS gombot"),                                           # hun
    (r"Xbox vezérlőpultot", "XMB-t"), (r"Xbox vezérlőpulton", "XMB-n"), (r"Xbox vezérlőpultba", "XMB-be"),
    (r"Xbox (?:Ú|ú)tmutató|Xbox vezérlőpult", "XMB"),
]] + [
    # Gamertag -> Online ID
    (rb"GAMERTAG", b"ONLINE ID"),
    (rb"Gamertag", b"Online ID"),
    (rb"gamertag", b"online ID"),
    # whatever else names the console ("Xbox 360: To ...", memory unit, headset, hard drive)
    (rb"XBOX" + _SP + rb"360", b"PS3"),
    (_X360, b"PS3"),
]


# exact replacements by string id, per language database (the USA disc: eng_us, fre_fr, spa_mx; the
# European discs add pol_pl, rus_ru, ger_de, ita_it, spa_es, cze_cz, hun_hu)
_ONLINE_MODES_CAPS = {"eng_us": "ONLINE GAME MODES", "fre_fr": "MODES DE JEU EN LIGNE", "spa_mx": "MODOS DE JUEGO EN L\u00cdNEA",
                      "ger_de": "ONLINE-SPIELMODI", "ita_it": "MODALIT\u00c0 DI GIOCO ONLINE", "spa_es": "MODOS DE JUEGO ONLINE",
                      "pol_pl": "TRYBY GRY ONLINE", "rus_ru": "\u0421\u0415\u0422\u0415\u0412\u042b\u0415 \u0420\u0415\u0416\u0418\u041c\u042b",
                      "cze_cz": "ON-LINE HERN\u00cd RE\u017dIMY", "hun_hu": "ONLINE J\u00c1T\u00c9KM\u00d3DOK"}
_ONLINE_MODES = {"eng_us": "Online Game Modes", "fre_fr": "Modes de jeu en ligne", "spa_mx": "Modos de juego en l\u00ednea",
                 "ger_de": "Online-Spielmodi", "ita_it": "Modalit\u00e0 di gioco online", "spa_es": "Modos de juego online",
                 "pol_pl": "Tryby gry online", "rus_ru": "\u0421\u0435\u0442\u0435\u0432\u044b\u0435 \u0440\u0435\u0436\u0438\u043c\u044b",
                 "cze_cz": "On-line hern\u00ed re\u017eimy", "hun_hu": "Online j\u00e1t\u00e9km\u00f3dok"}
STRING_EDITS = {
    # menu labels that are only the service name
    "Online": _ONLINE_MODES_CAPS,
    "XBOX_ONLINE_MENU": _ONLINE_MODES_CAPS,
    "GM_Online": _ONLINE_MODES,
    "VP_online": _ONLINE_MODES,
    "XBoxLive": _ONLINE_MODES,
    # the demo's "Quit Demo" main menu item, shown by patch_main_menu; the runtime quits to the desktop
    "QuitDemo": {"eng_us": "QUIT TO DESKTOP", "fre_fr": "QUITTER VERS LE BUREAU", "spa_mx": "SALIR AL ESCRITORIO",
                 "ger_de": "ZUR\u00dcCK ZUM DESKTOP", "ita_it": "ESCI AL DESKTOP", "spa_es": "SALIR AL ESCRITORIO",
                 "pol_pl": "WYJD\u0179 DO PULPITU", "rus_ru": "\u0412\u042b\u0425\u041e\u0414 \u041d\u0410 \u0420\u0410\u0411\u041e\u0427\u0418\u0419 \u0421\u0422\u041e\u041b",
                 "cze_cz": "UKON\u010cIT NA PLOCHU", "hun_hu": "KIL\u00c9P\u00c9S AZ ASZTALRA"},
    "DemoStringQuit": {"eng_us": "Are you sure you want to quit FIFA 10?",
                       "fre_fr": "Voulez-vous vraiment quitter FIFA 10 ?",
                       "spa_mx": "\u00bfSeguro que deseas salir de FIFA 10?",
                       "ger_de": "Willst du FIFA 10 wirklich beenden?",
                       "ita_it": "Sei sicuro di voler uscire da FIFA 10?",
                       "spa_es": "\u00bfSeguro que quieres salir de FIFA 10?",
                       "pol_pl": "Czy na pewno chcesz wyj\u015b\u0107 z gry FIFA 10?",
                       "rus_ru": "\u0412\u044b \u0443\u0432\u0435\u0440\u0435\u043d\u044b, \u0447\u0442\u043e \u0445\u043e\u0442\u0438\u0442\u0435 \u0432\u044b\u0439\u0442\u0438 \u0438\u0437 FIFA 10?",
                       "cze_cz": "Opravdu chcete ukon\u010dit FIFA 10?",
                       "hun_hu": "Biztosan ki akarsz l\u00e9pni a FIFA 10-b\u0151l?"},
    # "signed in to Xbox LIVE to connect to the EA servers" where the word order keeps the service in
    # (the other languages: _SIGNIN_RULES)
    "OSDK_SIGNIN_PLATFORM_REQUIRED": {
        "ger_de": "Du musst bei den EA-Servern angemeldet sein.",
        "pol_pl": "Musisz si\u0119 zalogowa\u0107 do serwer\u00f3w EA.",
        "rus_ru": "\u041d\u0435\u043e\u0431\u0445\u043e\u0434\u0438\u043c\u043e \u0432\u043e\u0439\u0442\u0438 \u043d\u0430 \u0441\u0435\u0440\u0432\u0435\u0440 EA.",
        "cze_cz": "Mus\u00edte b\u00fdt p\u0159ihl\u00e1\u0161eni k server\u016fm EA.",
        "hun_hu": "Be kell jelentkezned az EA szerverekre."},
}


def patch_text(text: bytes, lang: str | None = None) -> bytes:
    """TEXT_RULES on one string of language database `lang` (rules naming languages apply to those only)."""
    for rule in TEXT_RULES:
        if len(rule) == 3 and lang is not None and lang not in rule[2]:
            continue
        text = re.sub(rule[0], rule[1], text)
    return text


# PlayStation button style only: the tutorial videos' subtitles (TutorialVideo_*) name the Xbox
# buttons; with the PS3 videos (whose narration says the PS3 buttons) they name the DualShock's.
# Face buttons only after a word that introduces one ("press A", "appuyez sur A", "presiona A"),
# so the article "A" stays. Xbox -> PS3: A Cross, B Circle, X Square, Y Triangle, LB/RB L1/R1,
# LT/RT L2/R2, BACK SELECT.
def _names(cross, circle, square, triangle):
    return {b"A": cross.encode("utf-8"), b"B": circle.encode("utf-8"), b"X": square.encode("utf-8"), b"Y": triangle.encode("utf-8")}


PS_FACE = {
    "eng_us": _names("Cross", "Circle", "Square", "Triangle"),
    "fre_fr": _names("Croix", "Rond", "Carré", "Triangle"),
    "spa_mx": _names("X", "Círculo", "Cuadrado", "Triángulo"),
    # the European discs' languages
    "spa_es": _names("X", "Círculo", "Cuadrado", "Triángulo"),
    "ger_de": _names("Kreuz", "Kreis", "Quadrat", "Dreieck"),
    "ita_it": _names("croce", "cerchio", "quadrato", "triangolo"),
    "pol_pl": _names("krzyżyk", "kółko", "kwadrat", "trójkąt"),
    "rus_ru": _names("«крестик»", "«кружок»", "«квадрат»", "«треугольник»"),
    "cze_cz": _names("křížek", "kolečko", "čtverec", "trojúhelník"),
    "hun_hu": _names("kereszt", "kör", "négyzet", "háromszög"),
}
_WORD_START = rb"(?<![\w\x80-\xff])"   # (not after a letter: byte patterns' \b doesn't know UTF-8 letters)
PS_FACE_LEAD = {
    "eng_us": rb"\b(?:[Pp]ress(?:ing|ed)?|[Hh]old(?:ing)?|[Tt]ap(?:ping|ped)?|and|plus|or)",
    "fre_fr": rb"\b(?:sur|et|ou|[Mm]aintenez|[Mm]aintenant|enfonc\xc3\xa9e?)",
    "spa_mx": rb"\b(?:[Pp]resiona(?:ndo|do|r|s)?|[Pp]ulsa(?:ndo|r|s)?|[Mm]ant\xc3\xa9n|[Mm]anteniendo|[Mm]antener|"
              rb"[Mm]antengas|[Tt]oca|y|o)",
}
PS_FACE_LEAD["spa_es"] = rb"(?:" + PS_FACE_LEAD["spa_mx"] + rb"|\b(?:[Mm]antienes|[Pp]resionas))"
PS_FACE_LEAD.update({lang: _WORD_START + ("(?:" + words + ")").encode("utf-8") for lang, words in {
    "ger_de": "[Dd]rücke|[Dd]rückst|[Hh]alte|[Hh]ältst|[Aa]ntippen von|du|mit|dazu|erneut|und|jederzeit|Nächstes",
    "ita_it": "pulsante|pulsanti|[Pp]remi|premuto|e|o",
    "pol_pl": "przycisk|przycisku|przyciskiem",
    "rus_ru": "кнопку|кнопки|кнопкой|Нажмите|нажмите|нажм\\.|удерживайте|удерживать|нажатой|и|или",
    "cze_cz": "tlačítka|tlačítko|tlačítkem|tlačítku|držte",
}.items()})
# Hungarian: "nyomd meg az A gombot" -> "nyomd meg a kereszt gombot" (the article follows the new name)
_HUN_BUTTON = re.compile(rb"(?<![\w\x80-\xff])([Aa])z?(\x20|\xc2\xa0)([ABXY])(?=\x20gomb)")
# Shoulders: a DualShock's buttons are the Xbox pad's in place (bumpers L1/R1, triggers L2/R2;
# sprint = RT = R2), as the button icons are labelled.
PS_OTHER = [
    (rb"\bLB\b", b"L1"), (rb"\bRB\b", b"R1"), (rb"\bLT\b", b"L2"), (rb"\bRT\b", b"R2"),
    (rb"\bBACK\b", b"SELECT"),
    # Spanish names the bumpers and triggers in words
    (rb"(?:el )?bot\xc3\xb3n superior frontal izquierdo", b"L1"), (rb"(?:el )?bot\xc3\xb3n superior frontal derecho", b"R1"),
    (rb"(?:el )?gatillo izquierdo", b"L2"), (rb"(?:el )?gatillo derecho", b"R2"),
]


def patch_text_playstation(sid: str, lang: str, text: bytes) -> bytes:
    if not sid.startswith("TutorialVideo_") or lang not in PS_FACE:
        return text
    face = PS_FACE[lang]
    if lang == "hun_hu":
        text = _HUN_BUTTON.sub(lambda m: m.group(1) + m.group(2) + face[m.group(3)], text)
    else:
        text = re.sub(PS_FACE_LEAD[lang] + rb"((?:\x20|\xc2\xa0)(?:and hold |longuement sur |el bot\xc3\xb3n )?)([ABXY])\b(?![\-'\x27])",
                      lambda m: m.group(0)[:m.start(2) - m.start(0)] + face[m.group(2)], text)
    for pat, rep in PS_OTHER:
        text = re.sub(pat, rep, text)
    return text


# The game's text language (--language, e.g. ger_de): locale.big's locale.ini lists the disc's languages
# (AVAILABLE_LANG_n = ger,de) and the default; the game shows the console's language when the disc has
# it, else the default, or (Es/Cs/Hu disc, USE_LANGUAGE_SELECT = 1) asks. With only the chosen language
# listed it shows that one. None: the disc's own locale.ini.
LANGUAGE = None


def disc_languages(data_root: str) -> list[str]:
    """The text languages on the disc, e.g. ["fre_fr", "ger_de", "ita_it"] (default first)."""
    blob = open(os.path.join(data_root, "data", "loc", "locale.big"), "rb").read()
    for name, off, size in big4.read_index(blob)[0]:
        if name == "locale.ini":
            ini = blob[off:off + size].decode("latin1")
            default = re.search(r"(?m)^DEFAULT_LANGUAGE\s*=\s*(\w+),(\w+)", ini)
            langs = [f"{a}_{b}" for a, b in re.findall(r"(?m)^AVAILABLE_LANG_\d+\s*=\s*(\w+),(\w+)", ini)]
            if default and f"{default.group(1)}_{default.group(2)}" in langs:
                langs.remove(f"{default.group(1)}_{default.group(2)}")
                langs.insert(0, f"{default.group(1)}_{default.group(2)}")
            return langs
    return []


def restrict_language(ini: str, lang: str) -> str:
    code = lang.replace("_", ",")
    ini = re.sub(r"(?m)^USE_LANGUAGE_SELECT\s*=.*$", "USE_LANGUAGE_SELECT = 0", ini)
    ini = re.sub(r"(?m)^AVAILABLE_LANG_\d+\s*=.*(?:\r?\n|$)", "", ini)
    return re.sub(r"(?m)^DEFAULT_LANGUAGE\s*=.*$", f"DEFAULT_LANGUAGE = {code}\r\nAVAILABLE_LANG_1 = {code}", ini)


def build_locale(data_root: str, report: list, style: str | None = None, dst: str | None = None) -> None:
    src = os.path.join(data_root, "data", "loc", "locale.big")
    blob = open(src, "rb").read()
    files, _ = big4.read_index(blob)
    work = os.path.join(WORK, "locale_build" + (f"_{style}" if style else ""))
    for name, off, size in files:
        body = blob[off:off + size]
        if name == "locale.ini" and LANGUAGE:
            body = restrict_language(body.decode("latin1"), LANGUAGE).encode("latin1")
            print(f"  {name}: language {LANGUAGE}")
        if name.endswith(".db"):
            db = LocDb(body)
            edits = {}
            for _, sid, text in db.records():
                new = patch_text(text, os.path.basename(name)[:-3])
                lang = os.path.basename(name)[:-3]
                if sid.decode("utf-8") in STRING_EDITS and lang in STRING_EDITS[sid.decode("utf-8")]:
                    new = STRING_EDITS[sid.decode("utf-8")][lang].encode("utf-8")
                if style == "playstation":
                    new = patch_text_playstation(sid.decode("utf-8"), lang, new)
                if new != text:
                    edits[sid.decode("utf-8")] = new
                    report.append(f"{os.path.basename(name)}\t{sid.decode()}\t{new.decode('utf-8', 'replace')}")
            body = db.rebuild(edits)
            print(f"  {name}: {len(edits)} strings changed")
        path = os.path.join(work, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        open(path, "wb").write(body)
    with open(os.path.join(work, "_order.txt"), "w") as f:
        f.write("\n".join(n for n, _, _ in files))
    dst = dst or os.path.join(OUT, "data", "loc", "locale.big")
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    big4.pack(work, [n for n, _, _ in files], dst)
    print(f"  -> {dst}")


# ------------------------------------------------------------------------------------- buttons
# Button prompts are small APT movies: data/ui/external/ion_sports07/platform/{xenon,proxy}/art/
# <button>.big (an inner BIGF holding RefPack-compressed XPR2 DXT5 textures). The replacements are
# drawn by make_buttons.py. The outer archives data0/data1 (.big + .bh index) are copied into the
# overlay with the rebuilt button files appended at the end and both indexes pointed at them.
BUTTON_DIR = "data/ui/external/ion_sports07/platform/"


def read_bigf(blob: bytes):
    files, _ = big4.read_index(blob)
    return [(n, blob[o:o + s]) for n, o, s in files]


def write_bigf(entries) -> bytes:
    """Inner BIGF as EA writes it: names, "L286" 15 05 00 01, data aligned to 0x40, zero-size
    entries share the next offset, little-endian total = end of the last data."""
    header = 16 + sum(8 + len(n) + 1 for n, _ in entries) + 8
    pos = (header + 0x3F) & ~0x3F
    layout = []
    for n, b in entries:
        layout.append((n, pos, b))
        if b:
            pos = (pos + len(b) + 0x3F) & ~0x3F
    end = max((o + len(b) for _, o, b in layout if b), default=pos)
    end = (end + 3) & ~3          # EA: total (little-endian) = data end rounded up to 4 ...
    buf = bytearray(end + 16)     # ... followed by a 16-byte trailer (unknown purpose; zeroed)
    buf[0:4] = b"BIGF"
    struct.pack_into("<I", buf, 4, end)
    struct.pack_into(">II", buf, 8, len(entries), header)
    p = 16
    for n, o, b in layout:
        struct.pack_into(">II", buf, p, o, len(b))
        p += 8
        nb = n.encode("latin1") + b"\0"
        buf[p:p + len(nb)] = nb
        p += len(nb)
    buf[p:p + 8] = b"L286" + bytes([0x15, 0x05, 0x00, 0x01])
    for n, o, b in layout:
        buf[o:o + len(b)] = b
    return bytes(buf)


# Other UI movies that draw an Xbox 360 controller (icons / photos, see make_buttons.py)
CONTROLLER_FILES = [
    "data/ui/artassets/controllerimage/controller_xbox360.big",
    "data/ui/external/ion_sports07/components/stdcontroller.big",
    "data/ui/game/components/fifacontroller.big",
    "data/ui/game/screens/misc/profilepanels/8c_controllersetup.big",
    "data/ui/game/screens/settings/controllersetup.big",
]
PHOTO_SOURCES = ["data/ui/artassets/controllerimage/controller_ps3.big",
                 "data/ui/game/screens/misc/profilepanels/8c_controllersetup.big"]


def textures(blob: bytes):
    """(entry name, XPR2 bytes, was RefPack-compressed) for every texture in an inner BIGF."""
    for name, body in read_bigf(blob):
        packed = body[:2] == b"\x10\xFB"
        xpr = refpack.decompress(body) if packed else body
        if xpr[:4] == b"XPR2":
            yield name, xpr, packed


def _set_float(buf: bytearray, off: int, old: float, new: float):
    assert abs(struct.unpack_from(">f", buf, off)[0] - old) < 1e-3, (off, old)
    struct.pack_into(">f", buf, off, new)


def convert_controllers_movie(blob: bytes) -> bytes:
    """platform/*/art/controllers.big: the controller icon (texture 6, drawn at -2..62 x -2..46,
    texture rows below ~43 are clipped by the screens) plus a player-colour band (shape 4 = the
    top rows of mask texture 3, a 32x7 quad placed at (13.9, 34)) shaped for the Xbox pad's
    curved gap. For the DualShock 3 the band becomes a 32x12 trapezoid at (13.9, 27) that fills
    the notch between the grips exactly, like EA's PS3 version."""
    ents = dict(read_bigf(blob))
    order = [n for n, _ in read_bigf(blob)]
    # icon: EA's PS3 art in rows 1..41 (art notch: rows 29.4..41, x 20.6..43.4 widening to 15.5..48.5)
    for name, xpr, packed in textures(blob):
        if name == "6":
            img = make_buttons.ps3_controller_icon((64, 48), (2, 1, 62, 41))
        elif name == "3":
            img = Image.new("RGBA", (32, 32), (255, 255, 255, 0))
            d = ImageDraw.Draw(img)
            # mask u = texture x - 15.9, v = texture row - 29 (band placed at y = 27 -> texture 29)
            d.polygon([(4.7, 0), (27.5, 0), (32.4, 12), (-0.4, 12)], fill=(255, 255, 255, 255))
            d.rectangle((0, 12, 31, 31), fill=(255, 255, 255, 255))
        else:
            continue
        enc = xpr_tex.encode(xpr, img)
        ents[name] = refpack.compress(enc) if packed else enc
    geom = bytearray(ents["4"])                      # band quad: y 0..7 -> 0..12
    for i in (25, 57, 65):
        _set_float(geom, 4 * i, 7.0, 12.0)
    ents["4"] = bytes(geom)
    apt = bytearray(ents["0"])
    _set_float(apt, 0xF4, 7.0, 12.0)                 # shape bounds height
    _set_float(apt, 0x260, 34.0, 27.0)               # band placement: ty 34 -> 27
    ents["0"] = bytes(apt)
    return write_bigf([(n, ents[n]) for n in order])


# EA's own PS3 button art (ps3_data/: the PS3 disc's data*.big). Same 43 movies per set, same Apt
# version, big-endian like the Xbox 360's; the PS3 ones draw the button names as text (font "EA
# HelveticaNeue Con Bold") and keep their textures as DDS DXT5, which become XPR2 here (pixel for
# pixel, xpr_tex.from_dds). The PS3's art names the shoulders by the PS3 version's layout (the "lt"
# icon says L1); here a DualShock's buttons are the Xbox pad's in place (R2 = RT = sprint), so the
# shoulder icons' labels are swapped L1<->L2, R1<->R2 (text in the movies, same length).
_PS3_SHOULDER_LABELS = {b"\0L1\0": b"\0L2\0", b"\0L2\0": b"\0L1\0", b"\0R1\0": b"\0R2\0", b"\0R2\0": b"\0R1\0"}


def relabel_shoulders(data: bytes) -> bytes:
    pat = re.compile(b"|".join(re.escape(k) for k in _PS3_SHOULDER_LABELS))
    out = bytearray(data)
    for m in pat.finditer(data):
        out[m.start():m.end()] = _PS3_SHOULDER_LABELS[m.group(0)]
    return bytes(out)
PS3_DATA = os.path.join(os.path.dirname(HERE), "ps3_data")
_ps3_index = None


def ps3_file(path: str) -> bytes | None:
    """The PS3 disc's file for an Xbox 360 path (platform/xenon -> platform/ps3), if ps3_data/ has it."""
    global _ps3_index
    if _ps3_index is None:
        _ps3_index = {}
        for i in range(8):
            arc = os.path.join(PS3_DATA, f"data{i}.big")
            if not os.path.exists(arc):
                continue
            with open(arc, "rb") as f:
                hsize = struct.unpack(">I", f.read(16)[12:16])[0]
                f.seek(0)
                files, _ = big4.read_index(f.read(hsize + 16))
            for n, o, s in files:
                _ps3_index[n] = (arc, o, s)
    hit = _ps3_index.get(path.replace("/platform/xenon/", "/platform/ps3/"))
    if not hit:
        return None
    arc, o, s = hit
    with open(arc, "rb") as f:
        f.seek(o)
        return f.read(s)


def ps3_button_file(xbox_blob: bytes, ps3_blob: bytes) -> bytes:
    """EA's PS3 movie with its DDS textures as Xbox 360 XPR2 (template: the Xbox file's texture)."""
    template = next(xpr for _, xpr, _ in textures(xbox_blob))
    ents = read_bigf(ps3_blob)
    unpacked = {n: (refpack.decompress(b) if b[:2] == b"\x10\xFB" else b) for n, b in ents}
    # The A/B icons (a.big, b.big) hold both a circle and a cross and keep one by the PS3 system's
    # _global.gAdvanceIsCross (Japanese consoles confirm with the circle). The Xbox 360 game never
    # sets it, so the movie takes the circle-confirms branch: swapping the two (same-size) textures
    # makes that branch show the Western layout, cross = A (confirm), circle = B (back).
    dds = [n for n, d in unpacked.items() if d[:4] == b"DDS " and len(d) >= 128]
    if any(b"gAdvanceIsCross" in d for d in unpacked.values()):
        assert len(dds) == 2 and unpacked[dds[0]][12:20] == unpacked[dds[1]][12:20], dds
        unpacked[dds[0]], unpacked[dds[1]] = unpacked[dds[1]], unpacked[dds[0]]
    out = []
    for name, body in ents:
        if name in dds:
            body = refpack.compress(xpr_tex.from_dds(template, unpacked[name]))
        elif unpacked[name][:4] == b"Apt ":
            new = relabel_shoulders(unpacked[name])
            if new != unpacked[name]:
                body = refpack.compress(new) if body[:2] == b"\x10\xFB" else new
        out.append((name, body))
    return write_bigf(out)


def convert_button_file(path: str, blob: bytes, stick_bases: dict, photos: dict) -> bytes | None:
    """Returns the rebuilt inner BIGF with PlayStation textures, or None if nothing changes."""
    stem = path.rsplit("/", 1)[1][:-4]
    if path.startswith(BUTTON_DIR) and stem == "controllers":
        return convert_controllers_movie(blob)
    new_bodies = {}
    for name, xpr, packed in textures(blob):
        img = xpr_tex.decode(xpr)
        if (stem, name) in make_buttons.CONTROLLER_ICONS:
            bbox = img.getchannel("A").point(lambda v: 255 if v > 100 else 0).getbbox()
            new = make_buttons.ps3_controller_icon(img.size, bbox)
        elif (stem, name) in make_buttons.CONTROLLER_PHOTOS:
            new = make_buttons.fit_photo(photos[make_buttons.CONTROLLER_PHOTOS[(stem, name)]], img.size)
        elif path.startswith(BUTTON_DIR):
            new = make_buttons.make_icon(stem, name, img, stick_bases.get(stem[:3]))
        else:
            new = None
        if new is not None:
            enc = xpr_tex.encode(xpr, new)
            new_bodies[name] = refpack.compress(enc) if packed else enc
    if not new_bodies:
        return None
    return write_bigf([(n, new_bodies.get(n, b)) for n, b in read_bigf(blob)])


# ------------------------------------------------------------------------- menu input (PS3 tabs)
# EA's UI scripts use generic input codes. On Xbox the triggers send INPUTCODE.L1/R1 (tab
# switching; icon "LTRT") and the bumpers L2/R2 (icon "LBRB"). The PS3 version switches tabs with
# L1/R1, i.e. the bumpers. Menus only (gameplay never sees these codes):
#  * cafeloader: swap the values of INPUTCODE.L1<->L2 and R1<->R2 (306..309), so the bumpers
#    send the tab codes. The *_U release codes are derived from these and follow.
#  * every UI script: swap the icon names LTRT<->LBRB; the help bar / ticker / help popup icon
#    maps also swap LT<->LB and RT<->RB, so each code shows the art of the button that now sends
#    it. The art itself is labelled with the physical DualShock button (LB art = "L1").
CAFELOADER = "data/ui/external/cafe/cafefw/cafeloader.big"
ICON_MAP_FILES = ("data/ui/external/ion_sports07/components/stdticker.big",
                  "data/ui/external/ion_sports07/components/stdhelppopup.big",
                  "data/ui/game/components/panelhelpbar.big")
# offset in cafeloader's decompressed APT data -> (original, new) value byte of the push-short
CAFELOADER_CODES = {0x7E4 + 4: (0x32, 0x34), 0x7EC + 4: (0x33, 0x35), 0x7F4 + 4: (0x34, 0x32), 0x7FC + 4: (0x35, 0x33)}


def _unpack(body: bytes):
    return (refpack.decompress(body), True) if body[:2] == b"\x10\xFB" else (body, False)


def _repack(data: bytes, packed: bool) -> bytes:
    return refpack.compress(data) if packed else data


def swap_constant_strings(const: bytes, swaps: dict) -> tuple[bytes, int]:
    """APT constant file: rewrite string constants equal to a key of `swaps` (same length)."""
    out = bytearray(const)
    count, items = struct.unpack_from(">II", const, 0x18)
    n = 0
    for i in range(count):
        t, v = struct.unpack_from(">II", const, items + 8 * i)
        if t != 1:
            continue
        end = const.index(b"\0", v)
        s = const[v:end]
        if s in swaps:
            assert len(swaps[s]) == len(s)
            out[v:end] = swaps[s]
            n += 1
    return bytes(out), n


# Menus that place the imported tab icon straight on their timeline (not through the help bar):
# swap the import paths so the LTRT character shows the LBRB art (L1/R1) and vice versa.
IMPORT_SWAP_FILES = ()   # not needed: the paired icon art itself now says L1/R1 (see make_buttons.py)
_ART = b"external/ion_sports07/platform/proxy/art/"


# Menus draw "generic L1/R1" (tabs) with the LT/RT art, because on Xbox the triggers sent those
# codes. After the code swap the bumpers send them, so every menu movie imports LB art where it
# imported LT (and RB for RT, and the other way round). Movies shown during matches keep their
# imports: there the icons mean the physical buttons, which the art is labelled with.
_SINGLE_SWAP = {b"LT": b"LB", b"LB": b"LT", b"RT": b"RB", b"RB": b"RT"}
GAMEPLAY_MOVIES = ("/overlays/", "/instantreplay/", "screens/misc/replay.big", "13d_celebrations", "/debug/")


def swap_single_imports(data: bytes) -> tuple[bytes, int]:
    """An APT import record is the movie path followed by the symbol name it exports
    ("…/art/LT\0LT\0"); both are swapped, otherwise the player finds no such symbol and crashes."""
    buf = bytearray(data)
    n = 0
    for k, v in _SINGLE_SWAP.items():
        pat = _ART + k + b"\0" + k + b"\0"
        start = 0
        while (i := data.find(pat, start)) >= 0:
            j = i + len(_ART)
            buf[j:j + 2] = v                     # path
            buf[j + 3:j + 5] = v                 # exported symbol name
            n += 1
            start = i + 1
        bare = data.count(_ART + k + b"\0") - data.count(pat)
        if bare:
            print(f"    note: {bare} import(s) of {k.decode()} without the name right after; left alone")
    return bytes(buf), n


def is_menu_movie(path: str) -> bool:
    return path.startswith("data/ui/") and not any(g in path for g in GAMEPLAY_MOVIES)


def patch_menu_input(path: str, blob: bytes) -> bytes | None:
    ents = read_bigf(blob)
    changed = False
    new = []
    for name, body in ents:
        if name == "0" and path != CAFELOADER and is_menu_movie(path):
            data, packed = _unpack(body)
            data, n = swap_single_imports(data)
            if n:
                body, changed = _repack(data, packed), True
        if path in IMPORT_SWAP_FILES and name == "0":
            data, packed = _unpack(body)
            a, b = _ART + b"LTRT\0", _ART + b"LBRB\0"
            assert data.count(a) == 1 and data.count(b) == 1, path
            ia, ib = data.find(a), data.find(b)          # same length: swap in place
            buf = bytearray(data)
            buf[ia:ia + len(a)], buf[ib:ib + len(b)] = b, a
            data = bytes(buf)
            body, changed = _repack(data, packed), True
        elif path == CAFELOADER and name == "0":
            data, packed = _unpack(body)
            data = bytearray(data)
            for off, (old, val) in CAFELOADER_CODES.items():
                assert data[off] == old and data[off - 2:off] == b"\xB6\x01", (hex(off), data[off - 4:off + 2].hex())
                data[off] = val
            body, changed = _repack(bytes(data), packed), True
        elif name == "1":
            data, packed = _unpack(body)
            if data.startswith(b"Apt constant file"):
                # menu movies: icon names used by scripts follow the swapped import records
                swaps = dict(_SINGLE_SWAP) if is_menu_movie(path) else {}
                if not swaps:
                    new.append((name, body))
                    continue
                data, n = swap_constant_strings(data, swaps)
                if n:
                    body, changed = _repack(data, packed), True
        new.append((name, body))
    return write_bigf(new) if changed else None


def menu_input_files(blob_reader) -> list:
    """UI files whose scripts name the LTRT / LBRB icons (+ cafeloader)."""
    out = []
    for n, read in blob_reader:
        if n == CAFELOADER or n in IMPORT_SWAP_FILES or n in ICON_MAP_FILES:
            out.append(n)
            continue
        if not n.endswith(".big") or not is_menu_movie(n):
            continue
        b = read()
        if b[:4] != b"BIGF":
            continue
        try:
            for en, body in read_bigf(b):
                data, _ = _unpack(body)
                if en == "0" and any(_ART + k + b"\0" in data for k in _SINGLE_SWAP):
                    out.append(n)
                    break
                if en == "1" and any(b"\0" + k + b"\0" in data for k in _SINGLE_SWAP):
                    out.append(n)
                    break
        except Exception:
            pass
    return out


# ------------------------------------------------------------------------------- PC SETTINGS
# MY FIFA 10 > EA SPORTS EXTRAS > VIDEO CALIBRATION becomes "PC SETTINGS" and opens the calibration
# screen directly; the runtime shows its PC SETTINGS screen when that screen's file is read
# (pc_settings_trigger.txt). mainmenuitems' script, decompressed APT data:
#   0x2347..0x2380  objMainMenu.arrVideoSettings[0] = {...}; objMainMenu.arrVideoSettings[1] = {...}
#                   -> objMainMenu.arrVideoSettings = SCREEN.COMMON.CALIBRATION; + push/pop padding
#   0x2501          the VideoCalibration item's key "subMenu" (a2 f4) -> "screenID" (a2 f1)
MAINMENU = "data/ui/game/menus/mainmenuitems.big"
CALIBRATION = "data/ui/external/ion_sports07/screens/misc/calibration.big"
_MM_OLD = bytes.fromhex(
    "aeeba301144e59a2f2a301b9a2f171af04a301ba4ea301bb4eb502434f"
    "aeeba301144e5aa2f2a301bca2f171af04a301ba4ea301bb4eb502434f")
_MM_SET = bytes.fromhex("aeeba30114" "71af04a301ba4ea301bb4e" "4f")   # obj.arrVideoSettings = SCREEN.COMMON.CALIBRATION
_MM_PAD = bytes.fromhex("b50017") + bytes.fromhex("5917") * 19   # push 0/pop pairs, 41 bytes
assert len(_MM_SET) + len(_MM_PAD) == len(_MM_OLD) == 58
_QD_OLD = bytes.fromhex("a30131" "71a301324e124c9d00000009" "1771a301454ea21049")
_QD_NEW = bytes.fromhex("59") + bytes.fromhex("5917") * 10   # 21 bytes, as long as the condition


def patch_main_menu(blob: bytes) -> bytes:
    new = []
    for name, body in read_bigf(blob):
        if name == "0":
            data, packed = _unpack(body)
            data = bytearray(data)
            # (MY FIFA 10 > EA SPORTS EXTRAS > VIDEO CALIBRATION stays the game's own: the PC options
            # are on the GAME SETTINGS screen's DISPLAY / GRAPHICS / PERFORMANCE tabs, see
            # game/src/settings_tab.cpp. _MM_OLD/_MM_SET above were the old "PC SETTINGS" entry.)
            # root menu item "QuitDemo": isHidden = !_global.bIsDemo || _global.PLATFORM == "PS3"
            # -> isHidden = 0 (push 0 + push/pop padding). Its Yes callback, ION_Notification.QuitDemo,
            # is hooked by the game (Fix_QuitToDesktop) to close FIFA 10.
            assert bytes(data[0x187D:0x1895]) == _QD_OLD, "mainmenuitems: QuitDemo item"
            data[0x1880:0x1895] = _QD_NEW
            body = _repack(bytes(data), packed)
        new.append((name, body))
    return write_bigf(new)


def bh_read(bh: bytes):
    count = struct.unpack_from(">I", bh, 8)[0]
    return [list(struct.unpack_from(">IIIQ", bh, 16 + 20 * k)) for k in range(count)]


def patch_archive(data_root: str, arc: str, replace: dict, out_dir: str) -> None:
    """Writes <out_dir>/<arc>.big + .bh = original with `replace` {name: bytes} appended at the end."""
    src_big = os.path.join(data_root, arc + ".big")
    bh = bytearray(open(os.path.join(data_root, arc + ".bh"), "rb").read())
    with open(src_big, "rb") as f:
        head = f.read(16)
        hsize = struct.unpack_from(">I", head, 12)[0]
        f.seek(0)
        hdr = bytearray(f.read(hsize + 16))
    count = struct.unpack_from(">I", hdr, 8)[0]
    total = os.path.getsize(src_big)
    dst_big = os.path.join(out_dir, arc + ".big")
    os.makedirs(out_dir, exist_ok=True)
    shutil.copyfile(src_big, dst_big)
    entries = bh_read(bh)
    by_off = {e[0]: k for k, e in enumerate(entries)}
    pos, data_end = 16, struct.unpack_from(">I", bh, 16 + 20 * len(entries))[0]
    with open(dst_big, "r+b") as f:
        append_at = (total + 0xF) & ~0xF
        for _ in range(count):
            off, size = struct.unpack_from(">II", hdr, pos)
            end = hdr.index(b"\0", pos + 8)
            name = hdr[pos + 8:end].decode("latin1")
            if name in replace:
                body = replace[name]
                if name in ISOLATE:   # own 64 KB block: no other file shares its reads
                    append_at = (append_at + 0xFFFF) & ~0xFFFF
                f.seek(append_at)
                f.write(body + bytes(-len(body) % 16))
                struct.pack_into(">II", hdr, pos, append_at, len(body))
                k = by_off[off]
                entries[k][0:3] = [append_at, (len(body) + 0xF) & ~0xF, 0]
                if name in ISOLATE:
                    ISOLATE[name] = (arc, append_at, len(body))
                append_at += (len(body) + 0xF) & ~0xF
                if name in ISOLATE:
                    append_at = (append_at + 0xFFFF) & ~0xFFFF
                data_end = append_at
            pos = end + 1
        file_end = (append_at + 0xFFFF) & ~0xFFFF   # EA pads archives to 64 KB; the header
        struct.pack_into("<I", hdr, 4, file_end)     # (little-endian) holds the padded size
        f.seek(0)
        f.write(hdr)
        f.truncate(file_end)
    for k, e in enumerate(entries):
        struct.pack_into(">IIIQ", bh, 16 + 20 * k, *e)
    struct.pack_into(">I", bh, 16 + 20 * len(entries), data_end)
    open(os.path.join(out_dir, arc + ".bh"), "wb").write(bh)
    print(f"  {arc}: {len(replace)} files replaced -> {dst_big}")


ISOLATE: dict = {}


# Button styles. Each gets its own patched archives in OUT/buttons/<style>; the runtime mounts the
# folder named by its button_prompts setting (PC SETTINGS > Button Prompts) over OUT. "playstation"
# draws PS3 buttons + DualShock 3 art and uses L1/R1 for menu tabs; "xbox" keeps the game's own
# buttons and controls. Both get the menu changes (PC SETTINGS entry, QUIT TO DESKTOP).
BUTTON_STYLES = ("playstation", "xbox")


def build_buttons(data_root: str, previews: str, style: str = "playstation", out_dir: str = OUT) -> None:
    ps = style == "playstation"
    ISOLATE.clear()
    index = {}
    for i in range(8):
        with open(os.path.join(data_root, f"data{i}.big"), "rb") as f:
            hsize = struct.unpack(">I", f.read(16)[12:16])[0]
            f.seek(0)
            files, _ = big4.read_index(f.read(hsize + 16))
        for n, o, s in files:
            if (n.startswith(BUTTON_DIR) and n.endswith(".big")) or n in CONTROLLER_FILES or n in PHOTO_SOURCES:
                index.setdefault(f"data{i}", []).append((n, o, s))
            elif n in (MAINMENU, CALIBRATION):
                index.setdefault(f"data{i}", [])
    photos = {}
    for arc, files in (index.items() if ps else ()):
        with open(os.path.join(data_root, arc + ".big"), "rb") as f:
            for n, o, s in files:
                if n in PHOTO_SOURCES:
                    f.seek(o)
                    stem = n.rsplit("/", 1)[1][:-4]
                    for en, xpr, _ in textures(f.read(s)):
                        photos[(stem, en)] = xpr_tex.decode(xpr)
    for arc, files in index.items():
        blobs = {}
        with open(os.path.join(data_root, arc + ".big"), "rb") as f:
            for n, o, s in files:
                f.seek(o)
                blobs[n] = f.read(s)
        bases = {}
        for key in ("las", "ras"):
            for n, b in blobs.items():
                if n.endswith(f"/{key}_none.big"):
                    for en, body in read_bigf(b):
                        if body[:2] == b"\x10\xFB":
                            bases[key] = xpr_tex.decode(refpack.decompress(body))
        replace = {}
        for n, b in (blobs.items() if ps else ()):
            if n in PHOTO_SOURCES and n not in CONTROLLER_FILES:
                continue
            if n.startswith(BUTTON_DIR) and (theirs := ps3_file(n)) is not None:
                replace[n] = ps3_button_file(b, theirs)
                continue
            new = convert_button_file(n, b, bases, photos)
            if new is not None:
                replace[n] = new
        # menu input: PS3 tab buttons (see patch_menu_input)
        with open(os.path.join(data_root, arc + ".big"), "rb") as f:
            hsize = struct.unpack(">I", f.read(16)[12:16])[0]
            f.seek(0)
            all_files, _ = big4.read_index(f.read(hsize + 16))

            def reader(o, s):
                def read():
                    f.seek(o)
                    return f.read(s)
                return read

            sizes = {n: (o, s) for n, o, s in all_files}
            targets = menu_input_files((n, reader(o, s)) for n, o, s in all_files if s < 2_000_000) if ps else []
            n_menu = 0
            for n in targets:
                cur = replace.get(n) or reader(*sizes[n])()
                new = patch_menu_input(n, cur)
                if new is not None:
                    replace[n] = new
                    n_menu += 1
            # main menu: QUIT TO DESKTOP (the calibration screen is no longer moved: no PC SETTINGS entry)
            if MAINMENU in sizes:
                replace[MAINMENU] = patch_main_menu(replace.get(MAINMENU) or reader(*sizes[MAINMENU])())
        if not replace:
            continue   # nothing changed in this archive: the game's own file is used
        print(f"  {style} {arc}: menu input patched in {n_menu} UI files")
        patch_archive(data_root, arc, replace, out_dir)


UI_FONTS = {"data/ui/fonts/eahelveticaneuemed-mod.ttf": "ui_medium.ttf",
            "data/ui/fonts/eahelveticaneuehv-mod.ttf": "ui_heavy.ttf"}


def extract_ui_fonts(data_root: str) -> None:
    """The game's own UI fonts, for the runtime's PC SETTINGS screen (mods/out/fonts/)."""
    os.makedirs(os.path.join(OUT, "fonts"), exist_ok=True)
    for i in range(8):
        with open(os.path.join(data_root, f"data{i}.big"), "rb") as f:
            hsize = struct.unpack(">I", f.read(16)[12:16])[0]
            f.seek(0)
            files, _ = big4.read_index(f.read(hsize + 16))
            for n, o, s in files:
                if n in UI_FONTS:
                    f.seek(o)
                    body = f.read(s)
                    if body[:2] == b"\x10\xFB":
                        body = refpack.decompress(body)
                    dst = os.path.join(OUT, "fonts", UI_FONTS[n])
                    # unchanged fonts are left alone: a running launcher keeps them open
                    if not (os.path.exists(dst) and open(dst, "rb").read() == body):
                        open(dst, "wb").write(body)
                    print(f"  font {UI_FONTS[n]} ({len(body)} bytes)")


PS3_MOVIES = os.path.join(os.path.dirname(HERE), "ps3_movies")
# (bumped when the mod's contents change: the launcher rebuilds older builds)
BUILDER_VERSION = 2   # 2: European discs' languages, "signed in to the EA servers", --language


# EA's white DualShock icon in the PS3 copy: the PS3 button art's controller texture (128x64, the
# pad above its stand), cropped to the pad. Stands in for mods/ps3_controller_icon.png.
PS3_ICON_SOURCE = "data/ui/external/ion_sports07/platform/ps3/art/controllers.big"
PS3_ICON_CROP = (2, 2, 68, 45)


def ps3_dualshock_icon():
    blob = ps3_file(PS3_ICON_SOURCE)
    if blob is None:
        return None
    for _, data in read_bigf(blob):
        if len(data) > 1 and data[1] == 0xFB:
            try:
                data = refpack.decompress(data)
            except Exception:
                continue
        at = data.find(b"DDS ")
        while at >= 0:
            try:
                im = Image.open(io.BytesIO(data[at:])).convert("RGBA")
                if im.size == (128, 64):
                    return im.crop(PS3_ICON_CROP)
            except Exception:
                pass
            at = data.find(b"DDS ", at + 4)
    return None


def find_ps3_usrdir(folder: str) -> str | None:
    """The folder holding the PS3 disc's data0.big: the given one, its USRDIR or PS3_GAME/USRDIR."""
    for cand in (folder, os.path.join(folder, "USRDIR"), os.path.join(folder, "PS3_GAME", "USRDIR")):
        if os.path.isfile(os.path.join(cand, "data0.big")):
            return cand
    return None


def build_playstation_extras(data_root: str, out_dir: str) -> None:
    """The PlayStation style's own text (tutorial subtitles with PS3 buttons) and the PS3 tutorial
    videos (ps3_movies/, from the PS3 disc: same VP6 container and audio as the Xbox 360 ones). Only
    the videos that differ from the game's own are used (the logo movies are identical). Hard links
    where possible: the videos are 2.2 GB. The Xbox style keeps the game's own videos and text."""
    report = []
    print("  text (PlayStation tutorial subtitles):")
    build_locale(data_root, report, "playstation", os.path.join(out_dir, "data", "loc", "locale.big"))
    with open(os.path.join(REPORTS, "out_text_changes_playstation.tsv"), "w", encoding="utf-8") as f:
        f.write("\n".join(r for r in report if "\tTutorialVideo_" in r) + "\n")
    if not os.path.isdir(PS3_MOVIES):
        print(f"  no {PS3_MOVIES}: the tutorial videos stay the Xbox 360 ones")
        return
    dst_dir = os.path.join(out_dir, "data", "movies")
    os.makedirs(dst_dir, exist_ok=True)
    n = 0
    for name in sorted(os.listdir(PS3_MOVIES)):
        src, orig = os.path.join(PS3_MOVIES, name), os.path.join(data_root, "data", "movies", name)
        if not name.lower().endswith(".vp6"):
            continue
        if os.path.exists(orig) and os.path.getsize(orig) == os.path.getsize(src) and filecmp.cmp(orig, src, shallow=False):
            continue
        dst = os.path.join(dst_dir, name)
        if os.path.exists(dst):
            os.remove(dst)
        try:
            os.link(src, dst)
        except OSError:
            shutil.copyfile(src, dst)
        n += 1
    print(f"  {n} PS3 tutorial videos")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default=DEFAULT_DATA)
    ap.add_argument("--skip-buttons", action="store_true")
    ap.add_argument("--playstation-extras", action="store_true",
                    help="only the PlayStation style's subtitles and videos (into the existing buttons/playstation)")
    ap.add_argument("--ps3", help="your FIFA 10 PS3 copy (PS3_GAME\\USRDIR or a folder above it)")
    ap.add_argument("--out", help="output folder (default mods/out)")
    ap.add_argument("--work", help="scratch folder (default mods/work)")
    ap.add_argument("--language", help="the game's text language, one of the disc's (e.g. eng_us, ger_de, hun_hu); "
                                       "default: the game's own choice")
    ap.add_argument("--text-only", action="store_true",
                    help="only the text (locale.big) of an existing build: a new --language")
    args = ap.parse_args()
    global OUT, PS3_DATA, PS3_MOVIES, WORK, REPORTS, LANGUAGE
    if args.out:
        OUT = os.path.abspath(args.out)
    if args.work:
        WORK = REPORTS = os.path.abspath(args.work)
        os.makedirs(WORK, exist_ok=True)
    if args.language:
        langs = disc_languages(args.data)
        if args.language not in langs:
            raise SystemExit(f"--language {args.language}: this disc's languages are {', '.join(langs)}")
        LANGUAGE = args.language
    if args.ps3:
        usrdir = find_ps3_usrdir(args.ps3)
        if usrdir is None:
            raise SystemExit(f"--ps3: no FIFA 10 PS3 data (data0.big) in {args.ps3}")
        PS3_DATA = usrdir
        PS3_MOVIES = os.path.join(usrdir, "data", "movies")
        print(f"PS3 copy: {usrdir}")
    elif not os.path.isdir(PS3_DATA):
        print("no PS3 copy: drawn PlayStation buttons, Xbox 360 tutorial videos")
    if os.path.isdir(PS3_DATA) and not os.path.exists(make_buttons.PS3_ICON):
        make_buttons.PS3_ICON_IMAGE = ps3_dualshock_icon()
        print("PS3 controller icon: " + ("from the PS3 copy" if make_buttons.PS3_ICON_IMAGE else "not found (drawn)"))
    if args.playstation_extras:
        build_playstation_extras(args.data, os.path.join(OUT, "buttons", "playstation"))
        return
    if args.text_only:
        report = []
        print("text:")
        build_locale(args.data, report)
        ps_dir = os.path.join(OUT, "buttons", "playstation")
        if os.path.isdir(ps_dir):
            print("text (PlayStation style):")
            build_locale(args.data, [], "playstation", os.path.join(ps_dir, "data", "loc", "locale.big"))
        write_stamp(args)
        return
    report = []
    print("text:")
    build_locale(args.data, report)
    print("fonts:")
    extract_ui_fonts(args.data)
    if not args.skip_buttons:
        # archives from before button styles existed (now under buttons/<style>)
        for old in ("data0.big", "data0.bh", "data1.big", "data1.bh", "pc_settings_trigger.txt"):
            if os.path.exists(os.path.join(OUT, old)):
                os.remove(os.path.join(OUT, old))
        for style in BUTTON_STYLES:
            print(f"buttons ({style}):")
            out_dir = os.path.join(OUT, "buttons", style)
            if os.path.isdir(out_dir):
                shutil.rmtree(out_dir)
            build_buttons(args.data, WORK, style, out_dir)
            # (no pc_settings_trigger.txt: the runtime's EXTRAS > PC SETTINGS route is unused now)
            if style == "playstation":
                build_playstation_extras(args.data, out_dir)
    with open(os.path.join(REPORTS, "out_text_changes.tsv"), "w", encoding="utf-8") as f:
        f.write("\n".join(report) + "\n")
    print(f"{len(report)} strings changed; list in {os.path.join(REPORTS, 'out_text_changes.tsv')}")
    write_stamp(args)


def write_stamp(args) -> None:
    """What this build was made from (the launcher rebuilds when it changes)."""
    with open(os.path.join(OUT, "mod_build.txt"), "w", encoding="utf-8") as f:
        f.write(f"version={BUILDER_VERSION}\ndata={os.path.abspath(args.data)}\n"
                f"ps3={PS3_DATA if os.path.isdir(PS3_DATA) else ''}\nlanguage={LANGUAGE or ''}\n")


if __name__ == "__main__":
    main()
