import base64
import datetime
import json
import logging
import os
import re
import shutil
import struct
import subprocess
import textwrap
import time
import urllib.request
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

logger = logging.getLogger(__name__)

PRICONNE_RETL_REPO_URL = "https://github.com/ImaterialC/PriconneRe-TL.git"

# Japanese kana collation keys used by character sort index in game (never translate)
COLLATION_TEXT_IDS = {
    1264528800,  # CHARACTER_KANA_A
    1396196809,  # CHARACTER_KANA_N
    1494424835,  # CHARACTER_KANA_SO
    1422318528,  # CHARACTER_KANA_TA
    1626577707,  # CHARACTER_KANA_HO
    1857597950,  # CHARACTER_KANA_MA
}

MASTER_CATEGORIES = {
    "Character",
    "Item",
    "Ex Equip",
    "Enemy",
    "PrincessKnight",
    "Adventure",
    "Album",
}

DUAL_MASTER_UI_CATEGORIES = {
    "Mission",
    "DawnLabyrinth",
    "Caravan",
    "Dimension",
    "Abyss Battle",
}

DUAL_MASTER_UI_FILES = {
    "en_story_titles.txt",
    "World names.txt",
    "Title.txt",
    "Quest.txt",
    "QuestSP.txt",
    "Synthesis.txt",
    "Status.txt",
    "ProfileTemplateName.txt",
}

DUAL_STORY_MASTER_UI_FILES = {
    "TitleCards_MainStories.txt",
    "TitleCards_2.txt",
    "StorySum_Card.txt",
}

STORY_CATEGORIES = {
    "Story",
    "Event",
    "Home Screen",
    "GuildHouse",
}

IGNORE_TEXT_FILES = {
    "01.font.txt",
    "_01.font.txt",
    "Version.txt",
    "_01.resizer.txt",
    "_02.resizer.txt",
}

WATERMARK_SUBSTRINGS = (
    "Priconne TL Team",
    "Cornelia",
    "Shinkirou",
    "Nonstopmop",
)

# ---------------------------------------------------------------------------
# Validation Guards & Sanitation
# ---------------------------------------------------------------------------
RE_UNEXPANDED_BACKREF = re.compile(r"\$[0-9{&+_]")
RE_CSHARP_PLACEHOLDER = re.compile(r"\{([0-9a-zA-Z_]+(?::[^}]*)?)\}")
RE_PRINTF_PLACEHOLDER = re.compile(r"%[-+0-9#]*[a-zA-Z]")

KANA_ROW_HEADERS = {
    "あ行", "か行", "さ行", "た行", "な行",
    "は行", "ま行", "や行", "ら行", "わ行",
}

KANA_ROW_TEXT_IDS = {
    1589732171,  # あ行
    1273188934,  # か行
    1130139678,  # さ行
    1460614543,  # た行
    1476440918,  # な行
    1132106240,  # は行
    1377390082,  # ま行
    1911916170,  # や行
    1822824453,  # ら行
    1387847270,  # わ行
}


def has_unexpanded_backreferences(text: str) -> bool:
    """Returns True if text contains unexpanded regex backreferences ($1..$9, ${...}, $&, $+ , $_)."""
    if "$" not in text:
        return False
    return bool(RE_UNEXPANDED_BACKREF.search(text))


def extract_placeholders(text: str) -> Tuple[Set[str], List[str]]:
    """Extracts C# placeholder keys (with format specifiers) and printf format specifiers."""
    cs_keys = set(RE_CSHARP_PLACEHOLDER.findall(text))
    printf_specs = sorted(RE_PRINTF_PLACEHOLDER.findall(text))
    return cs_keys, printf_specs


def validate_placeholder_parity(jp_text: str, en_text: str) -> bool:
    """
    Ensures all placeholders in jp_text strictly match placeholders in en_text,
    including format specifier parity, and en_text does not introduce extra placeholders.
    """
    jp_cs, jp_pf = extract_placeholders(jp_text)
    en_cs, en_pf = extract_placeholders(en_text)

    # Placeholder set in EN must strictly equal the placeholder set in JP
    if jp_cs != en_cs:
        return False

    # All printf placeholders in JP must match in EN
    if jp_pf != en_pf:
        return False

    return True


def is_short_or_kana_row(jp_text: str) -> bool:
    """
    Returns True if text is a single-character string or kana row header
    that should not be generically matched from translation dictionaries.
    """
    s = jp_text.strip()
    if len(s) <= 1:
        return True
    if s in KANA_ROW_HEADERS:
        return True
    return False


CAUTION_TEXTS = {
    "■ご注意■": "■ Notice ■",
    "このアプリは基本無料で遊べますが、": "This application is free to play,",
    "一部有料でアイテムを買うこともできます。": "but some in-game items can be purchased for a fee.",
    "このアプリは基本無料で遊べますが、一部有料でアイテムを買うこともできます。": (
        "This application is free to play, but you can also purchase some paid items."
    ),
    "■未成年（１８歳未満）の方へ■": "■ To Minors (Under 18 Years Old) ■",
    "このアプリを遊ぶときは、法定代理人（ご両親等）の許可をもらってください。": (
        "Please obtain permission from a parent or legal guardian before playing."
    ),
    "有料でアイテムを買うときは、必ず法定代理人（ご両親等）に許可をもらうか、": (
        "When purchasing paid items, always obtain permission from a parent or guardian,"
    ),
    "一緒に買うようにしてください。": "or make the purchase together with them.",
    "有料でアイテムを買うときは、必ず法定代理人（ご両親等）に許可をもらうか、一緒に買うようにしてください。": (
        "When purchasing paid items, be sure to obtain permission from your legal guardian (parents, etc.) or purchase them together."
    ),
    "アプリの利用方法（利用時間等）は、法定代理人（ご両親等）とよく相談して決めてください。": (
        "Please consult your parent or guardian regarding play time and app usage."
    ),
    "ちゅうい": " ",
    "きほんむりょう": " ",
    "あそ": " ",
    "あそぶ": " ",
    "いちぶゆうりょう": " ",
    "か": " ",
    "みせいねん": " ",
    "さいみまん": " ",
    "かた": " ",
    "ほうていだいりにん": " ",
    "りょうしんなど": " ",
    "きょか": " ",
    "ゆうりょう": " ",
    "かなら": " ",
    "いっしょ": " ",
    "りようほうほう": " ",
    "りようじかんなど": " ",
    "そうだん": " ",
    "き": " ",
    "推奨": "Rec.",
    "[FFBB00,CE4F00]推奨[-]": "[FFBB00,CE4F00]Rec.[-]",
    "連携済み": "Linked",
    "未連携": "Not Linked",
    "容量不足": "Insufficient Space",
    "不具合情報": "Bug Information",
    "データダウンロード": "Data Download",
    "タイトルへ": "To Title",
    "チュートリアルプレイ中にダウンロードをします。": "Download during the tutorial.",
    "その後、チュートリアルプレイ中にもダウンロードをします。": "Afterwards, download during the tutorial.",
    "すべてのデータのダウンロードを行います。\n通信環境の良いところでの\nダウンロードを推奨いたします。\nダウンロードを開始してよろしいですか？\n": (
        "Download all data.\nWe recommend downloading with a good connection.\nAre you sure you want to start the download?\n"
    ),
    "以上のデータはダウンロード画面以外のチュートリアルプレイ中にもダウンロードします。": (
        "The above data will also be downloaded during the tutorial."
    ),
    "[FF7C4E,D62146]以上のデータはダウンロード画面以外のチュートリアルプレイ中にもダウンロードします。[-]": (
        "[FF7C4E,D62146]The above data will also be downloaded during the tutorial.[-]"
    ),
    "高画質版（約{0}MB）": "HQ (±{0}MB)",
    "標準版（約{0}MB）": "Standard (±{0}MB)",
    "ON（約{0}MB）": "ON (±{0}MB)",
    "約{0}MBのデータダウンロードを開始します。": "Starting download of approx. {0}MB of data.",
    "{0}へのサインインを行いますか？": "Sign in to {0}?",
    "Google Playへのサインインを行いますか？": "Sign in to Google Play?",
    "[3C404E]Google Playへのサインインを行いますか？[-]": "[3C404E]Sign in to Google Play?[-]",
    "{0}へのサインイン": "Sign in to {0}",
    "Google Playへのサインイン": "Sign in to Google Play",
    "[3C404E]Google Playへのサインイン[-]": "[3C404E]Sign in to Google Play[-]",
    "アラームとリマインダーの設定が許可されていない\nため、通知が通常よりも遅れて届くことがあります。\n設定アプリから、アラームとリマインダーの\n設定を許可してください。\n\n※本設定についておわかりにならないことがあった\n場合は、ご利用の携帯電話会社や、端末の製造元に\nお問い合わせください。": (
        "Because Alarms & Reminders permission is not granted,\n"
        "notifications may arrive later than usual.\n"
        "Please allow Alarms & Reminders in the\n"
        "Settings app.\n\n"
        "*If you are unsure about this setting,\n"
        "please contact your mobile carrier or\n"
        "device manufacturer."
    ),
}

BUILTIN_STORY_TEXTS = {
    "チュートリアル１１": "Tutorial 11",
    "各キャラのレベルは\nプレイヤーレベルの値が最大となります。\nミッション達成によって\nプレイヤー経験値を得られるので\n毎日達成して、\nより強いパーティを目指しましょう。": (
        "A character's max level is capped by your player level.\n"
        "You can earn player EXP by completing missions,\n"
        "so be sure to complete them daily\n"
        "and build an even stronger party."
    ),
    "わたくしから今お伝えできることは、\nこれで全てです。\n今後もこのように、\n少しずつ仲間を増やし、\n共に冒険を続けてまいりましょう。": (
        "That is everything I can share with you for now.\n"
        "Let us continue gathering companions little by little\n"
        "and embark on our adventures together."
    ),
    # Arc 3 Chapter 9 Episode 7 Cutscene (220900701) authentic lines
    "皆さんに、癒しの加護を！\nそ～れ！": "May everyone receive the blessing of healing!\nHere we go!",
    "行きましょう、みんな！": "Let's go, everyone!",
    "各地から宝物と魔力を蒐集し、ジオ・テオゴニアの地層深くへとそれを隠匿した。": (
        "He collected treasures and magical power from all over, and concealed them deep within the strata of Geo Theogonia."
    ),
}

BUILTIN_GUILDHOUSE_COMMENTS = {
    "ここに帰るのも\n久しぶり…あれから\n変わったところは\nあるかしら？": "It's been a while since I came back here... I wonder if anything has changed since then?",
    "バイトも復帰しなきゃ\nうちのギルドにとって\n食費は重要だもの…！": "I need to get back to my part-time job soon. Food expenses are crucial for our guild, after all...!",
    "コッコロマ…っ\n…うぅ…\nこの癖は\n直らないのね…": "Kokkoro-ma... ah...\n...Ugh...\nI guess this habit really won't go away...",
    "この世界はまだまだ\n知らないことだらけね\n『裏世界』とか…": "This world is still full of things I don't know about...\nLike the 'Reverse World'...",
    "必ずみんなを\n助け出してみせるわ\n…もちろん、兄さんも": "I swear I'll save everyone.\n...Of course, that includes you, Big Brother.",
    "またみんなと\n暮らせるなんて…\n夢じゃ、ないのよね": "Being able to live with everyone again...\nIt really isn't a dream, is it?",
    "たくさんの人が\n私に優しくしてくれる\n…だからこそ、私も\n頼れる人になりたいわ": "So many people treat me with kindness...\n...That's why I want to become someone reliable too.",
    "次はランドソルの\n街の外にも行きたいわ\nあの…よかったらまた\n一緒に回ってくれる？": "Next time, I'd like to go outside the city of Landosol.\nUm... if it's alright, would you walk with me again?",
    "独りぼっちで眠るのは\nやっぱり寂しかったわ\n…みんなで雑魚寝？\nそんなの…絶対やるわ": "Sleeping all alone was really lonely after all...\n...Sleeping together in a big pile with everyone?\nI'm definitely doing that.",
    "ネビアってば大泣きで\n私を出迎えてくれたの\n…すごく嬉しかったわ": "Nebia welcomed me back in tears...\n...I was so, so happy.",
    "この翼、陽に当たると\n本当に綺麗よね…\n自分のだけれど、つい\nずっと見ちゃうもの": "These wings are really beautiful in the sunlight...\nEven though they're mine, I can't help staring at them.",
    "おにーたんっ♪\n…呼びたくなっただけ\n本当にそれだけよっ？": "Big Bro-ther♪\n...I just felt like calling you that!\nReally, that's all, okay?!",
    "どうしたの？\n…ふふっ、安心して\nこれからもずっと\n私はここにいるわ": "What's wrong?\n...Fufu, don't worry.\nFrom now on, I'll always be right here.",
    "みんな起きだす時間ね\n街が活気づいてく感じ\n嫌いじゃないわ": "It's time for everyone to wake up.\nI don't mind the feeling of the town coming to life.",
    "【美食殿】のお昼は\nいつも美味しいから\nまた太っちゃいそうね": "Lunch with the Gourmet Guild is always so delicious, I feel like I'm going to gain weight again.",
    "おやすみなさい\n明日も、その先も\n一緒に冒険しましょう": "Good night.\nTomorrow, and every day after, let's go on adventures together.",
    "休憩も大事…よね\nじゃあ遠慮なく…\nふぅ～…♪": "Taking a break is important too... right?\nThen if you don't mind...\nWhew...♪",
    "はぁ…ふわふわ…♪\nこのかわいさには\nもう抗えないわ…": "Haa... so soft and fluffy...♪\nI just can't resist this cuteness anymore...",
    "落ち着く香り…\nこの匂いを嗅いでると\n帰ってきたなって\n思うわね": "A calming scent...\nWhenever I smell this, I really feel like I'm home.",
    "みんなで野宿した時も\n焚火の明かりを見て\nすごく安心したのよね": "When we all camped out together, seeing the campfire light brought me so much peace of mind.",
    "ペコリーヌさんには\n負けるけど…\n美味しくって手が\n止まらないわ…！": "I can't match Pecorine-san, but...\nit's so delicious I can't stop eating...!",
    "プリンセスフォーム…\n一体どういう仕組みで\n発動するのか、文献に\n書いてないかしら…": "Princess Form...\nI wonder if there's any literature explaining how it actually works...",
}

BUILTIN_CONST_TEXT = {
    "1088755450": "■ Notice ■",
    "1766244337": "This application is free to play,",
    "1223808344": "but some in-game items can be purchased for a fee.",
    "2106295383": "■ To Minors (Under 18 Years Old) ■",
    "1664674454": "Please obtain permission from a parent or legal guardian before playing.",
    "1749011080": "When purchasing paid items, always obtain permission from a parent or guardian,",
    "1530285497": "or make the purchase together with them.",
    "1247740125": "Please consult your parent or guardian regarding play time and app usage.",
    "2012910501": " ",
    "1187014601": " ",
    "1775956019": " ",
    "1881548454": " ",
    "1527729277": " ",
    "1361456080": " ",
    "1343306297": " ",
    "1944455930": " ",
    "1321621170": " ",
    "1200883785": " ",
    "1530821908": " ",
    "1876778091": " ",
    "1190134706": " ",
    "1986085240": " ",
    "1990235754": " ",
    "1626379634": " ",
    "1676637170": " ",
    "1829706543": " ",
    "1576431125": "Rec.",
    "1708933524": "The above data will also be downloaded during the tutorial.",
    "1155346196": "HQ (±{0}MB)",
    "1135779801": "Standard (±{0}MB)",
    "2057645354": "ON (±{0}MB)",
    "1298388503": "Starting download of approx. {0}MB of data.",
    "2009093196": (
        "Because Alarms & Reminders permission is not granted,\n"
        "notifications may arrive later than usual.\n"
        "Please allow Alarms & Reminders in the\n"
        "Settings app.\n\n"
        "*If you are unsure about this setting,\n"
        "please contact your mobile carrier or\n"
        "device manufacturer."
    ),
    "1726408213": "Sign in to {0}?",
    "1952497147": "Sign in to {0}",
    "2007626952": "Settings",
    "1398878167": "Close",
    "1991075926": "Notification Settings",
    "1205536826": "Download Settings",
    "1588052938": "Data Link",
    "1289238651": "Data Link",
    "1967903006": "Terms of Use / Privacy Policy",
    "1661826819": "Cancel",
    "1164254531": "■ Voice Data Download",
    "2042656849": "Menu",
    "2025851719": "Support",
    "1800869426": "Downloading",
    "1909253880": "Starting Game",
    "1120990836": "Download all data.\nWe recommend downloading with a good connection.\nAre you sure you want to start the download?\n",
    "1730218355": "Download additional data.",
    "1787529309": "Download during the tutorial.",
    "1424995085": "Afterwards, download during the tutorial.",
    "1774411767": "You need to download data\nto proceed with the game.",
    "1156605934": "Linked",
    "2068993301": "Insufficient Space",
    "1468463403": "Bug Information",
    "1527083439": "Data Download",
    "1623978863": "To Title",
    "1806149370": "If you retire, {0} Stamina will be lost.\nDo you want to proceed?",
    "1807787918": "Even if you lose or retire from battle,\n{0} challenge attempt(s) will be lost.",
    "1992549603": "NORMAL Quest Drops {0}x!",
    "1618870998": "Downloading additional data.",
    "1192276378": "Downloading additional data.",
    "1359205797": "Set whether or not to show an alert if total monthly purchases are about to exceed ¥100,000.",
    "2027255019": "■ Movie Quality Settings",
    "2094226327": "Data Repair",
    "1652837593": "Batch Download",
    "1330876455": "Agree",
    "1404058453": "Configure data download settings.\n*You can change this later in-game.",
    "1692917142": "Delete User Data",
    "1220923637": "Due to the large data size, please download over a stable connection.",
    "1677585375": "External Transmission of Information",
    "1981357012": "Notices",
    "1766999790": "Enjoy scenes with full animation.",
    "1432360287": "Enjoy the story with full voice acting. *Can be toggled later in-game.",
    "1722433197": "Player Name Registration",
    "1941873397": "Please enter a Player Name.",
    "1285045487": "Register",
    "1900725003": "Downloading Data",
    "1376756424": "※Ensure you have a good connection.\nDownload times may vary depending on your network speed.",
    # Event date range format rules (開催期間: {0}～{1} / 開催日時: {0}～{1})
    "1175511400": "Event Period: {0}～{1}",
    "1231210799": "Event Period: {0}～{1}",
    "1309577616": "Event Period: {0}～{1}",
    "1505831027": "Event Period: {0}～{1}",
    "1601885615": "Event Period: {0}～{1}",
    "1680683772": "Event Period: {0}～{1}",
    "1797593231": "Event Period: {0}～{1}",
    "2106173539": "Event Period: {0}～{1}",
    "2109166363": "Event Period: {0}～{1}",
    "1398909302": "Event Period: Until {0}",
    "1485222208": "Transcendent Awakening",
    # Princess Knight elements, templates, and stat labels
    "1522723406": "Fire",
    "1392619409": "Water",
    "1707583628": "Wind",
    "1154604448": "Light",
    "1556709897": "Dark",
    "1794015119": "Fire",
    "1903248866": "Water",
    "2019995263": "Wind",
    "1663517747": "All Characters",
    "1137980084": "Full Heal All Characters",
    "1083850752": "{talentName} Characters",
    "1507749983": "{0} ATK",
    "2057484368": "{talentName} ATK\n+{enhanceRate}",
    "1546197734": "[3C404E]{talentName} Char. {parameterName} UP [-][FFBB00,CE4F00]+{enhanceValue}{percentage}[-][3C404E][-]",
    "1337927956": "Avg {0:F2}s / {1}pt",
    # Bond Rank-Up, Bond Pt, and Love Animation ConstText entries
    "1138568198": "Unlock with 500 Bond Pt",
    "1205303627": "View Bond\nAnimation",
    "1292693718": "{0}'s Bond Rank\nhas reached {1}.",
    "1340280133": "Bond Pt Earned",
    "1480676687": "Total Bond Rank of {0}\nMembers >= {1}",
    "1496481928": "Cannot select quantity when Bond Rank is maxed.",
    "1577780255": "Bond Rank {0}",
    "1595462582": "Bond Rank can only be raised 1 at a time.",
    "1658639763": "Skip Bond Animation",
    "1663812963": "Bond Diary Unlocked",
    "1682484197": "*Raising Bond Rank unlocks character stories.",
    "1685160046": "Max Bond Rank",
    "1694725489": "{0}'s Bond Rank >= {1}",
    "1706319899": "Unlock with 1000 Bond Pt",
    "1789728436": "Cannot receive\nEXP & Bond Pt",
    "1813371934": "Required Bond Rank",
    "1851515176": "Bond Points",
    "1925142649": "Unlock with 100 Bond Pt",
    "1948608768": "Bond Rank {0}",
    "2106657402": "Bond Points",
    "1586071115": "Connect {0}",
}

BUILTIN_STORY_CHAPTER_TITLES: Dict[str, str] = {
    "驀進！ バンディ・シスターズ": "Forward, Bandy Sisters!",
    "驀進！　バンディ・シスターズ": "Forward, Bandy Sisters!",
    "宝石兎と天使の雷": "The Jeweled Rabbit and Angel's Lightning",
    "存亡のジオ・テオゴニア": "The Survival of Gio Teogonia",
    "シェフィ救出作戦": "Sheffy Rescue Operation",
    "闇謀のジオ・ニヴルヘル": "The Dark Scheme of Gio Niflhel",
    "侵食する“正義”": 'The Erosion of "Justice"',
    "闇の底の死闘": "Deadly Battle in the Depths of Darkness",
    "降り立つ幻境": "Falling into a Vision",
    "アルシャトの誘惑": "Alshat's Temptation",
    "嚮導幼君": "Little Guidance",
    "三つ巴の争覇": "Three-way Conflict for Supremacy",
    "Re:alize": "Re:alize",
    "凶兆のトリガー": "Ill Omen Trigger",
    "ロボリマ来襲！": "Attack of Robo-Lima!",
    "バトルオブランドソル": "Battle of Landosol",
    "仕込まれた罠": "The Set-Up Trap",
    "ランファ、頑張る": "Ranpha Does Her Best",
    "『R』vs『Q』": '"R" vs "Q"',
    "『ira』": '"Ira"',
}

BUILTIN_UI_SETTINGS: Dict[str, Dict[str, object]] = {
    "_Game/UI Root/Normal/FrontMask/SplashPanel/ViewSplash/Description_1/Txt_line_1": {
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "_Game/UI Root/Normal/FrontMask/SplashPanel/ViewSplash/Description_1/Txt_line_2": {
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "_Game/UI Root/Normal/FrontMask/SplashPanel/ViewSplash/Description_2/Txt_line_1": {
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "_Game/UI Root/Normal/FrontMask/SplashPanel/ViewSplash/Description_2/Txt_line_2": {
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "_Game/UI Root/Normal/FrontMask/SplashPanel/ViewSplash/Description_2/Txt_line_3": {
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "_Game/UI Root/Normal/FrontMask/SplashPanel/ViewSplash/Description_2/Txt_line_4": {
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "**/DialogDownloadSelect/SelectParts/MovieSelect/HighSelect/Recommended": {
        "font_size": 16,
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "**/DialogDownloadSelect/SelectParts/VoiceSelect/OnSelect/Recommended": {
        "font_size": 16,
        "overflow": "ShrinkContent",
        "max_lines": 1,
    },
    "**/PartsStoryPlate/**/TitleObject/storyTitleLabel": {
        "font_size": 16,
        "offset_x": 45,
        "width": 220,
        "alignment": 1,
        "max_lines": 1,
        "overflow": "ShrinkContent",
    },
    "**/PartsStoryPlate/**/storyTitleLabel": {
        "font_size": 16,
        "offset_x": 45,
        "width": 220,
        "alignment": 1,
        "max_lines": 1,
        "overflow": "ShrinkContent",
    },
    "**/ViewStoryEvent*/**/storyTitleLabel": {
        "font_size": 16,
        "offset_x": 45,
        "width": 220,
        "alignment": 1,
        "max_lines": 1,
        "overflow": "ShrinkContent",
    },
}


def has_kana_or_kanji(text: str) -> bool:
    for ch in text:
        cp = ord(ch)
        if (
            (0x3041 <= cp <= 0x309F)
            or (0x30A1 <= cp <= 0x30FA)
            or (0x30FD <= cp <= 0x30FF)
            or (0x4E00 <= cp <= 0x9FFF)
            or (0x3400 <= cp <= 0x4DBF)
        ):
            return True
    return False


def contains_daringtact_japanese_range(text: str) -> bool:
    """Matches Il2CppUtils::ContainsJapanese in DaringTact C++ runtime."""
    for ch in text:
        cp = ord(ch)
        if (
            (0x3040 <= cp <= 0x309F)
            or (0x30A0 <= cp <= 0x30FF)
            or (0x4E00 <= cp <= 0x9FFF)
            or (0x3000 <= cp <= 0x303F)
        ):
            return True
    return False


_CJK_PUNCT_TRANSLATION = str.maketrans(
    {
        "\u3000": " ",
        "\u3001": ", ",
        "\u3002": ". ",
        "\u300c": '"',
        "\u300d": '"',
        "\u300e": "'",
        "\u300f": "'",
        "\u3010": "[",
        "\u3011": "]",
        "\u3014": "[",
        "\u3015": "]",
        "\u301c": "~",
        "\u30fb": "·",
        "\u30fc": "-",
    }
)


def sanitize_english_for_story_timeline(text: str) -> str:
    """
    Ensure translated English story strings do not contain CJK codepoints in
    0x3000..0x303F or 0x30A0..0x30FF (like '・', '　', '【', '】') so DaringTact's
    LoadStoryTimelineFile (`!Il2CppUtils::ContainsJapanese(entry.text)`) accepts them
    natively without needing `trans_text` / `trans_name` fields.
    """
    if not text or has_kana_or_kanji(text):
        return text
    cleaned = text.translate(_CJK_PUNCT_TRANSLATION)
    if not contains_daringtact_japanese_range(cleaned):
        return cleaned
    out = []
    for ch in cleaned:
        cp = ord(ch)
        if (0x3000 <= cp <= 0x303F) or (0x30A0 <= cp <= 0x30FF):
            out.append(" ")
        else:
            out.append(ch)
    return "".join(out)


_RE_RUBY = re.compile(r"\[rub:[^\]]*\]|\[/rub\]|\[dot\]|\[/dot\]|\[-\]|\[/?[biusca]\]|\[[0-9A-Fa-f]{6}\]")


def strip_ruby_and_tags(text: str) -> str:
    if "[" not in text:
        return text
    return _RE_RUBY.sub("", text)


def split_unescaped_equals(line: str) -> Optional[Tuple[str, str]]:
    """Split on the first unescaped '=' (not preceded by an odd number of backslashes)."""
    n = len(line)
    bs = 0
    for idx in range(n):
        ch = line[idx]
        if ch == "\\":
            bs += 1
        elif ch == "=":
            if bs % 2 == 0:
                return line[:idx], line[idx + 1 :]
            bs = 0
        else:
            bs = 0
    return None


def unescape_bepinex_str(s: str) -> str:
    if len(s) >= 2 and s[0] == '"' and s[-1] == '"':
        s = s[1:-1]
    s = s.replace(r"\=", "=").replace(r"\"", '"')
    s = s.replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
    return s


_ROMAN_GLYPH_MAP = str.maketrans(
    {
        "Ⅰ": "I", "Ⅱ": "II", "Ⅲ": "III", "Ⅳ": "IV", "Ⅴ": "V",
        "Ⅵ": "VI", "Ⅶ": "VII", "Ⅷ": "VIII", "Ⅸ": "IX", "Ⅹ": "X",
        "ⅰ": "I", "ⅱ": "II", "ⅲ": "III", "ⅳ": "IV", "ⅴ": "V",
        "ⅵ": "VI", "ⅶ": "VII", "ⅷ": "VIII", "ⅸ": "IX", "ⅹ": "X",
    }
)


def roman_to_int(token: str) -> Optional[int]:
    t = token.strip()
    if not t:
        return None
    if t.isdigit():
        return int(t)
    t = t.translate(_ROMAN_GLYPH_MAP).upper()
    vals = {"I": 1, "V": 5, "X": 10, "L": 50, "C": 100}
    total = 0
    prev = 0
    for ch in reversed(t):
        v = vals.get(ch)
        if v is None:
            return None
        if v < prev:
            total -= v
        else:
            total += v
            prev = v
    return total if total > 0 else None


_RE_STORY_PART_CH_EP = re.compile(r"^第?(\d+)部[\s　]*第(\d+)章[\s　]*第([0-9.]+)話$")
_RE_STORY_PART_CH_INT = re.compile(r"^第?(\d+)部[\s　]*第(\d+)章[\s　]*幕間(?:・([ⅠⅡⅢⅣⅤⅥⅦⅧⅨⅩIVXivx0-9]+))?$")
_RE_STORY_PART_CH_OPEN = re.compile(r"^第?(\d+)部[\s　]*第(\d+)章[\s　]*(オープニング|エンディング)$")
_RE_STORY_PART_CH = re.compile(r"^第?(\d+)部[\s　]*第(\d+)章$")
_RE_STORY_CH_INT = re.compile(r"^第(\d+)章[\s　]*幕間(?:・([ⅠⅡⅢⅣⅤⅥⅦⅧⅨⅩIVXivx0-9]+))?$")
_RE_STORY_CH = re.compile(r"^第(\d+)章$")
_RE_STORY_INT_ONLY = re.compile(r"^幕間・([ⅠⅡⅢⅣⅤⅥⅦⅧⅨⅩIVXivx0-9]+)$")
_RE_STORY_KANJI_PART_CH = re.compile(r"^第?([0-9一二三四五六七八九十]+)部[\s　]*第?([0-9一二三四五六七八九十]+)章(?:[\s　]+(.*))?$")

_KANJI_DIGITS = {"一": 1, "二": 2, "三": 3, "四": 4, "五": 5, "六": 6, "七": 7, "八": 8, "九": 9, "十": 10}

def parse_num_token(tok: str) -> Optional[int]:
    if not tok:
        return None
    if tok.isdigit():
        return int(tok)
    if tok in _KANJI_DIGITS:
        return _KANJI_DIGITS[tok]
    return roman_to_int(tok)


def translate_story_heading(jp_val: str, extra_map: Optional[Dict[str, str]] = None) -> Optional[str]:
    s = jp_val.strip().rstrip("\u3000")
    if not s:
        return None
    if s in ("序章", "プロローグ"):
        return "Prologue"
    if s in ("終章", "最終章"):
        return "Final Chapter"
    if s == "幕間":
        return "Interlude"
    m = _RE_STORY_PART_CH_EP.match(s)
    if m:
        return f"Part {int(m.group(1))} Ch. {int(m.group(2))} Ep. {m.group(3)}"
    m = _RE_STORY_PART_CH_INT.match(s)
    if m:
        base = f"Part {int(m.group(1))} Ch. {int(m.group(2))} Interlude"
        if m.group(3):
            num = roman_to_int(m.group(3))
            return f"{base} {num}" if num is not None else f"{base} {m.group(3)}"
        return base
    m = _RE_STORY_PART_CH_OPEN.match(s)
    if m:
        suffix = "Opening" if m.group(3) == "オープニング" else "Ending"
        return f"Part {int(m.group(1))} Ch. {int(m.group(2))} {suffix}"
    m = _RE_STORY_PART_CH.match(s)
    if m:
        return f"Part {int(m.group(1))} Ch. {int(m.group(2))}"
    m = _RE_STORY_KANJI_PART_CH.match(s)
    if m:
        p = parse_num_token(m.group(1))
        c = parse_num_token(m.group(2))
        extra = m.group(3)
        if p is not None and c is not None:
            if extra:
                extra_clean = extra.strip()
                en_extra = extra_map.get(extra_clean) if extra_map else None
                if en_extra:
                    return f"Part {p} Ch. {c}: {en_extra}"
                return f"Part {p} Ch. {c} {extra_clean}"
            return f"Part {p} Ch. {c}"
    m = _RE_STORY_CH_INT.match(s)
    if m:
        base = f"Chapter {int(m.group(1))} Interlude"
        if m.group(2):
            num = roman_to_int(m.group(2))
            return f"{base} {num}" if num is not None else f"{base} {m.group(2)}"
        return base
    m = _RE_STORY_CH.match(s)
    if m:
        return f"Chapter {int(m.group(1))}"
    m = _RE_STORY_INT_ONLY.match(s)
    if m:
        num = roman_to_int(m.group(1))
        return f"Interlude {num}" if num is not None else None
    return None


def wrap_bond_dialogue_text(en: str, width: int = 45) -> str:
    if not en:
        return en
    norm = en.replace("\\n", "\n").replace("\r\n", "\n").replace("\r", "\n")
    has_trailing_nl = norm.endswith("\n")
    core = norm.rstrip("\n").strip()
    if not core or "\n" in core or len(core) <= width:
        return en
    # Preserve outer [XXXXXX]...[-] wrapper if present without wrapping across mid-line tags
    prefix = ""
    suffix = ""
    if len(core) >= 11 and core[0] == "[" and core[7] == "]" and core.endswith("[-]"):
        tag = core[1:7]
        if all(c in "0123456789abcdefABCDEF" for c in tag):
            prefix = core[:8]
            suffix = "[-]"
            core = core[8:-3].strip()
    if "[" in core and "]" in core:
        return en
    wrapped_lines = textwrap.wrap(
        core,
        width=width,
        break_long_words=False,
        break_on_hyphens=False,
    )
    if not wrapped_lines:
        return en
    result = prefix + "\n".join(wrapped_lines) + suffix
    if has_trailing_nl:
        result += "\n"
    return result


_RE_STORYSUM_DOT_NOSPACE = re.compile(r"(?<!\.)(?<!\bMr)(?<!\bMs)(?<!\bDr)(?<!\bSt)(?<!\bCh)(?<!\bEp)(?<!\bPt)(?<!\bvs)\.([A-Z])")


def expand_story_sum_variants(jp: str, en: str) -> List[Tuple[str, str]]:
    clean_en = _RE_STORYSUM_DOT_NOSPACE.sub(r". \1", en)
    if "{playername}" in jp and "Oni-chan" in clean_en:
        clean_en = clean_en.replace("Oni-chan", "{playername}")
    # Normalize dumper player names (Giovanni, G\niovanni, Yuuki) and {playername} to {0}
    for pat in (r"G(?:\n|\\n)?iovanni", r"\bYuuki\b", r"\{playername\}"):
        jp = re.sub(pat, "{0}", jp, flags=re.IGNORECASE)
        clean_en = re.sub(pat, "{0}", clean_en, flags=re.IGNORECASE if pat.startswith("\\{") else 0)
    variants: List[Tuple[str, str]] = [(jp, clean_en)]
    canon_jp = jp.replace("重症を負う", "重傷を負う").replace("\u30d8と", "\u3078と")
    if canon_jp != jp:
        variants.append((canon_jp, clean_en))
    return variants


def normalize_newlines(text: str) -> str:
    if not text:
        return ""
    return text.replace("\\n", "\n").replace("\r\n", "\n").replace("\r", "\n")


def normalize_story_newlines(text: str) -> str:
    if not text:
        return ""
    s = normalize_newlines(text)
    out: List[str] = []
    last_nl = False
    for ch in s:
        if ch == "\n":
            if not last_nl:
                out.append("\n")
                last_nl = True
        else:
            out.append(ch)
            last_nl = False
    return "".join(out).strip("\n")


def split_quoted_assignment(rest: str) -> Optional[Tuple[str, str]]:
    rest = rest.strip()
    if not rest:
        return None
    if rest[0] == '"':
        i = 1
        while i < len(rest):
            if rest[i] == "\\" and i + 1 < len(rest):
                i += 2
                continue
            if rest[i] == '"':
                eq = rest.find("=", i + 1)
                if eq == -1:
                    return None
                pat = rest[1:i]
                rep = rest[eq + 1 :].strip()
                if len(rep) >= 2 and rep[0] == '"' and rep[-1] == '"':
                    rep = rep[1:-1]
                return pat, rep
            i += 1
        return None
    if "=" not in rest:
        return None
    pat, rep = rest.split("=", 1)
    pat = pat.strip()
    rep = rep.strip()
    if len(pat) >= 2 and pat[0] == '"' and pat[-1] == '"':
        pat = pat[1:-1]
    if len(rep) >= 2 and rep[0] == '"' and rep[-1] == '"':
        rep = rep[1:-1]
    return pat, rep


def normalize_dotnet_named_groups(pattern: str, replacement: str) -> Tuple[str, str]:
    named_groups: List[Tuple[str, int]] = []
    out_pat: List[str] = []
    in_cc = False
    group_idx = 0
    i = 0
    n = len(pattern)

    while i < n:
        c = pattern[i]
        if c == "\\" and i + 1 < n:
            nxt = pattern[i + 1]
            # Python `re` dislikes unnecessary escapes on non-ASCII chars like `\（`
            if ord(nxt) >= 0x80:
                out_pat.append(nxt)
            else:
                out_pat.append(c)
                out_pat.append(nxt)
            i += 2
            continue
        if c == "[" and not in_cc:
            in_cc = True
            out_pat.append(c)
            i += 1
            continue
        if c == "]" and in_cc:
            in_cc = False
            out_pat.append(c)
            i += 1
            continue
        if not in_cc and c == "(":
            if i + 1 < n and pattern[i + 1] == "?":
                if i + 3 < n and pattern[i + 2] == "<" and pattern[i + 3] not in ("=", "!"):
                    close_angle = pattern.find(">", i + 3)
                    if close_angle != -1:
                        gname = pattern[i + 3 : close_angle]
                        group_idx += 1
                        named_groups.append((gname, group_idx))
                        out_pat.append("(")
                        i = close_angle + 1
                        continue
            else:
                group_idx += 1
        out_pat.append(c)
        i += 1

    norm_pat = "".join(out_pat)
    norm_rep = replacement
    for gname, idx in named_groups:
        norm_rep = norm_rep.replace(f"${{{gname}}}", f"${{{idx}}}")
    return norm_pat, norm_rep


def extract_mandatory_prefilter(pattern: str) -> str:
    """
    Extract the longest mandatory literal substring at top-level (depth 0, no top-level '|')
    so we can index regex rules by 2-char grams for ultra-fast offline matching.
    """
    # Check for top-level alternation
    in_cc = False
    depth = 0
    i = 0
    n = len(pattern)
    while i < n:
        c = pattern[i]
        if c == "\\" and i + 1 < n:
            i += 2
            continue
        if c == "[" and not in_cc:
            in_cc = True
        elif c == "]" and in_cc:
            in_cc = False
        elif not in_cc:
            if c == "(":
                depth += 1
            elif c == ")" and depth > 0:
                depth -= 1
            elif c == "|" and depth == 0:
                return ""
        i += 1

    runs: List[str] = []
    cur: List[str] = []
    in_cc = False
    depth = 0
    i = 0
    while i < n:
        c = pattern[i]
        if in_cc:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == "]":
                in_cc = False
            i += 1
            continue
        if depth > 0:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == "[":
                in_cc = True
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            i += 1
            continue

        if c == "\\":
            if i + 1 < n:
                nxt = pattern[i + 1]
                if nxt in "dDwWsSbBAbZzpPux0123456789nrtfv":
                    if cur:
                        runs.append("".join(cur))
                        cur = []
                else:
                    # Check if followed by ? or * or {0
                    after = pattern[i + 2] if i + 2 < n else ""
                    if after in ("?", "*", "{"):
                        if cur:
                            runs.append("".join(cur))
                            cur = []
                    else:
                        cur.append(nxt)
                i += 2
                continue
        if c in "^$.|+":
            if cur:
                runs.append("".join(cur))
                cur = []
            i += 1
            continue
        if c in ("?", "*", "{"):
            if cur:
                cur.pop()
                runs.append("".join(cur))
                cur = []
            if c == "{":
                close_b = pattern.find("}", i + 1)
                if close_b != -1:
                    i = close_b + 1
                    continue
            i += 1
            continue
        if c == "[":
            if cur:
                runs.append("".join(cur))
                cur = []
            in_cc = True
            i += 1
            continue
        if c == "(":
            if cur:
                runs.append("".join(cur))
                cur = []
            depth = 1
            i += 1
            continue

        # Check if next char makes this literal optional
        after = pattern[i + 1] if i + 1 < n else ""
        if after in ("?", "*", "{"):
            if cur:
                runs.append("".join(cur))
                cur = []
        else:
            cur.append(c)
        i += 1

    if cur:
        runs.append("".join(cur))

    best = ""
    for r in runs:
        if len(r) > len(best):
            best = r
    return best


_RE_BACKREF = re.compile(r"\$(?:\{(\d+)\}|(\d+)|(\$)|(&))")


class CompiledRegexRule:
    __slots__ = ("pattern_str", "regex", "replacement", "is_splitter", "prefilter")

    def __init__(self, pattern_str: str, regex: re.Pattern, replacement: str, is_splitter: bool, prefilter: str):
        self.pattern_str = pattern_str
        self.regex = regex
        self.replacement = replacement
        self.is_splitter = is_splitter
        self.prefilter = prefilter


_RE_FONT_SUFFIX = re.compile(r"\(font\s*=[^)]*\)", re.IGNORECASE)


def normalize_hierarchy_path(raw_path: str) -> str:
    p = raw_path.strip().lstrip("/").replace(r"\=", "=")
    segments = []
    for seg in p.split("/"):
        s = seg.replace("(Clone)", "")
        s = _RE_FONT_SUFFIX.sub("", s).strip()
        if s:
            segments.append(s)
    return "/".join(segments)


def parse_resizer_file(file_path: Path, ui_settings: Dict[str, Dict[str, object]]) -> int:
    count = 0
    re_size = re.compile(r"ChangeFontSize\(\s*(\d+)\s*\)", re.IGNORECASE)
    re_scale = re.compile(r"ChangeFontSizeByPercentage\(\s*([0-9]*\.?[0-9]+)\s*\)", re.IGNORECASE)

    with open(file_path, "r", encoding="utf-8-sig", errors="replace") as fp:
        for raw_line in fp:
            line = raw_line.strip()
            if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
                continue
            sp = split_unescaped_equals(line)
            if sp is None:
                continue
            lhs, rhs = sp
            norm_path = normalize_hierarchy_path(lhs)
            if not norm_path:
                continue

            entry = dict(ui_settings.get(norm_path, {}))
            matched = False
            m_sz = re_size.search(rhs)
            if m_sz:
                entry["font_size"] = int(m_sz.group(1))
                matched = True
            m_sc = re_scale.search(rhs)
            if m_sc:
                entry["font_size_scale"] = float(m_sc.group(1))
                matched = True

            if matched:
                ui_settings[norm_path] = entry
                count += 1
    return count


def _finalize_template(jp: str, en: str) -> Optional[Tuple[str, str]]:
    jp = jp.replace(r"\[", "[").replace(r"\]", "]")
    jp = jp.replace(r"\(", "(").replace(r"\)", ")")
    jp = jp.replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
    jp = jp.replace(r"\.", ".").replace(r"\?", "?")
    if ".*?" in jp or ".*" in jp or ".+" in jp:
        return None
    en = en.replace(r"\[", "[").replace(r"\]", "]")
    en = en.replace(r"\(", "(").replace(r"\)", ")")
    en = en.replace(r"\.", ".")
    return jp, en


def convert_safe_regex_to_template(norm_pat: str, norm_repl: str) -> List[Tuple[str, str]]:
    """
    Converts safe PriconneRe-TL regex patterns with simple capture groups into {0}/{1} format
    templates so ConstText format strings and normalized UILabel strings match them cleanly.
    Returns a list of (jp_template, en_template) tuples (including BBCode-stripped variants).
    """
    p = norm_pat.strip()
    r = norm_repl.strip()
    r = r.replace(r"\"", '"').replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
    if p.startswith("^"):
        p = p[1:]
    if p.endswith("$"):
        p = p[:-1]

    results: List[Tuple[str, str]] = []

    # 1. Download size in parentheses: \((...)\)
    m_p = re.search(r"\\\((.+?)\\\)", p)
    if m_p:
        inside = m_p.group(1).strip()
        # 1a. 2-group size: ([.0-9]+) ([MG])B or ([0-9,.]+) ([MG])B
        if re.match(r"^\(\[[0-9.,\-]+\]\+\)\s*\(\[[A-Za-z\-]+\]\+?\)B?$", inside):
            m_r = re.search(r"\(\$(?:\{1\}|1)\s*\$(?:\{2\}|2)[A-Za-z]*\)", r)
            if m_r:
                jp_tpl = p[: m_p.start()] + "({0})" + p[m_p.end() :]
                en_tpl = r[: m_r.start()] + "({0})" + r[m_r.end() :]
                res = _finalize_template(jp_tpl, en_tpl)
                if res:
                    results.append(res)
        # 1b. 1-group size: ([0-9.,]+ [A-Z]+), ([.0-9]+ MB), ([0-9,.]+) ([MG])B
        elif re.match(r"^\(\[[0-9.,\-]+\]\+\s*(?:\[[A-Za-z\-]+\]\+?[A-Za-z]*|[A-Za-z]+)\)$", inside):
            m_r = re.search(r"\(\$(?:\{1\}|1)\)", r)
            if m_r:
                jp_tpl = p[: m_p.start()] + "({0})" + p[m_p.end() :]
                en_tpl = r[: m_r.start()] + "({0})" + r[m_r.end() :]
                res = _finalize_template(jp_tpl, en_tpl)
                if res:
                    results.append(res)

    # 2. Approximate size in parentheses: （約([0-9,.]+)MB） or （約(\d+)MB）
    m_p2 = re.search(r"（約(.+?)MB）", p)
    m_r2 = re.search(r"[（\(]±\$(?:\{1\}|1)MB[）\)]", r) if m_p2 else None
    if m_p2 and m_r2:
        jp_tpl = p[: m_p2.start()] + "（約{0}MB）" + p[m_p2.end() :]
        en_tpl = r[: m_r2.start()] + "(±{0}MB)" + r[m_r2.end() :]
        res = _finalize_template(jp_tpl, en_tpl)
        if res:
            results.append(res)
    elif re.search(r"約(.+?)MB", p):
        # 3. Data download approx: 約(\d+)MB
        m_p3 = re.search(r"約(.+?)MB", p)
        m_r3 = re.search(r"\$(?:\{1\}|1)MB", r)
        if m_p3 and m_r3:
            jp_tpl = p[: m_p3.start()] + "約{0}MB" + p[m_p3.end() :]
            en_tpl = r[: m_r3.start()] + "{0}MB" + r[m_r3.end() :]
            res = _finalize_template(jp_tpl, en_tpl)
            if res:
                results.append(res)

    out: List[Tuple[str, str]] = []
    seen: Set[Tuple[str, str]] = set()
    for jp, en in results:
        if has_unexpanded_backreferences(en) or not validate_placeholder_parity(jp, en):
            continue
        if (jp, en) not in seen:
            seen.add((jp, en))
            out.append((jp, en))
        stripped_jp = strip_ruby_and_tags(jp)
        stripped_en = strip_ruby_and_tags(en)
        if stripped_jp and stripped_jp != jp:
            if not has_unexpanded_backreferences(stripped_en) and validate_placeholder_parity(stripped_jp, stripped_en):
                pair = (stripped_jp, stripped_en if stripped_en else en)
                if pair not in seen:
                    seen.add(pair)
                    out.append(pair)
    return out


# ---------------------------------------------------------------------------
# Pure-Python UnityFS + LZ4 + Priconne Story Bytecode Extractor
# ---------------------------------------------------------------------------

def lz4_decompress_block(src: bytes, uncompressed_size: int) -> bytes:
    out = bytearray()
    i = 0
    n = len(src)
    while i < n and len(out) < uncompressed_size:
        token = src[i]
        i += 1
        lit_len = token >> 4
        if lit_len == 15:
            while i < n:
                b = src[i]
                i += 1
                lit_len += b
                if b != 255:
                    break
        out.extend(src[i : i + lit_len])
        i += lit_len
        if i >= n or len(out) >= uncompressed_size:
            break

        offset = src[i] | (src[i + 1] << 8)
        i += 2
        if offset <= 0 or offset > len(out):
            raise ValueError(f"Invalid LZ4 match offset {offset}")

        match_len = (token & 0x0F) + 4
        if (token & 0x0F) == 15:
            while i < n:
                b = src[i]
                i += 1
                match_len += b
                if b != 255:
                    break

        start = len(out) - offset
        if offset >= match_len:
            out.extend(out[start : start + match_len])
        else:
            for k in range(match_len):
                out.append(out[start + k])

    return bytes(out[:uncompressed_size])


def unpack_unityfs_primary_node(path: Path) -> bytes:
    data = path.read_bytes()
    end0 = data.index(b"\x00", 0)
    if data[:end0] != b"UnityFS":
        raise ValueError("Not a UnityFS bundle")
    p = end0 + 1
    ver = struct.unpack_from(">I", data, p)[0]
    p += 4
    p = data.index(b"\x00", p) + 1
    p = data.index(b"\x00", p) + 1

    size, c_ib, u_ib, flags = struct.unpack_from(">QIII", data, p)
    p += 20
    if ver >= 7:
        p = (p + 15) & ~15

    if flags & 0x80:
        ib_raw = data[size - c_ib : size]
        if flags & 0x200:
            p = (p + 15) & ~15
    else:
        if flags & 0x200:
            p = (p + 15) & ~15
        ib_raw = data[p : p + c_ib]
        p += c_ib
        if flags & 0x200:
            p = (p + 15) & ~15

    comp = flags & 0x3F
    if comp in (2, 3):
        ib = lz4_decompress_block(ib_raw, u_ib)
    elif comp == 0:
        ib = ib_raw
    else:
        raise ValueError(f"Unsupported UnityFS metadata compression {comp}")

    q = 16
    blk_cnt = struct.unpack_from(">I", ib, q)[0]
    q += 4
    blocks: List[Tuple[int, int, int]] = []
    for _ in range(blk_cnt):
        blocks.append(struct.unpack_from(">IIH", ib, q))
        q += 10

    node_cnt = struct.unpack_from(">I", ib, q)[0]
    q += 4
    nodes: List[Tuple[int, int, str]] = []
    for _ in range(node_cnt):
        n_off, n_sz, _ = struct.unpack_from(">QQI", ib, q)
        q += 20
        end_n = ib.index(b"\x00", q)
        n_name = ib[q:end_n].decode("utf-8", "replace")
        q = end_n + 1
        nodes.append((n_off, n_sz, n_name))

    stream = bytearray()
    cur = p
    for u_sz, c_sz, b_flg in blocks:
        chunk = data[cur : cur + c_sz]
        cur += c_sz
        b_comp = b_flg & 0x3F
        if b_comp in (2, 3):
            stream.extend(lz4_decompress_block(chunk, u_sz))
        elif b_comp == 0:
            stream.extend(chunk)
        else:
            raise ValueError(f"Unsupported UnityFS block compression {b_comp}")

    for n_off, n_sz, n_name in nodes:
        if not n_name.endswith(".resS") and not n_name.endswith(".resource"):
            return bytes(stream[n_off : n_off + n_sz])
    return bytes(stream[nodes[0][0] : nodes[0][0] + nodes[0][1]])


def extract_textasset_script_bytes(serialized_file: bytes, asset_name: str) -> bytes:
    if len(serialized_file) < 20:
        return b""
    data_off = struct.unpack_from(">I", serialized_file, 12)[0]
    if data_off >= len(serialized_file):
        return b""
    dsec = serialized_file[data_off:]
    needle = struct.pack("<I", len(asset_name)) + asset_name.encode("ascii")

    start = 0
    aligned_name_len = 4 + ((len(asset_name) + 3) & ~3)
    while True:
        idx = dsec.find(needle, start)
        if idx < 0:
            return b""
        off = idx + aligned_name_len
        if off + 4 <= len(dsec):
            slen = struct.unpack_from("<I", dsec, off)[0]
            if 2 <= slen <= len(dsec) - off - 4:
                cand = dsec[off + 4 : off + 4 + slen]
                if len(cand) >= 6:
                    cid, alen = struct.unpack_from(">HI", cand, 0)
                    if cid < 300 and alen <= len(cand) - 6:
                        return cand
        start = idx + 4


def extract_movie_subtitles_from_serialized(
    serialized_file: bytes, movie_id: str
) -> List[Dict[str, object]]:
    """Extract MovieSubtitleData cue array from an unpacked Unity serialized file."""
    import math

    if len(serialized_file) < 20:
        return []
    data_off = struct.unpack_from(">I", serialized_file, 12)[0]
    if data_off >= len(serialized_file):
        data_off = 0
    dsec = serialized_file[data_off:]

    name = f"movie_{movie_id}".encode("ascii")
    needle = struct.pack("<I", len(name)) + name
    search_start = 0

    while True:
        idx = dsec.find(needle, search_start)
        if idx < 0:
            break
        search_start = idx + 1

        off = idx + 4 + ((len(name) + 3) & ~3)
        if off + 4 > len(dsec):
            continue
        cnt = struct.unpack_from("<I", dsec, off)[0]
        if cnt < 1 or cnt > 5000:
            continue

        pos = off + 4
        cues: List[Dict[str, object]] = []
        valid = True
        for i in range(cnt):
            if pos + 12 > len(dsec):
                valid = False
                break
            st, en, tlen = struct.unpack_from("<ffI", dsec, pos)
            pos += 12
            if (
                not math.isfinite(st)
                or not math.isfinite(en)
                or st < 0.0
                or en < 0.0
                or st > 3600.0
                or en > 3600.0
                or tlen > 16384
                or pos + tlen > len(dsec)
            ):
                valid = False
                break
            try:
                txt = dsec[pos : pos + tlen].decode("utf-8")
            except UnicodeDecodeError:
                valid = False
                break
            pos += (tlen + 3) & ~3
            if en < st:
                st, en = en, st
            txt = txt.replace("\r\n", "\n").replace("\r", "\n")
            cues.append(
                {
                    "index": i,
                    "start_time": round(float(st), 4),
                    "end_time": round(float(en), 4),
                    "text": txt,
                }
            )
        if valid and cues:
            return cues

    return []


def parse_priconne_story_commands(raw_script: bytes) -> List[Tuple[int, List[str]]]:
    pos = 0
    n = len(raw_script)
    cmds: List[Tuple[int, List[str]]] = []

    while pos + 2 <= n:
        cmd_id = struct.unpack_from(">H", raw_script, pos)[0]
        pos += 2
        args: List[str] = []
        while pos + 4 <= n:
            alen = struct.unpack_from(">I", raw_script, pos)[0]
            pos += 4
            if alen == 0:
                break
            enc = raw_script[pos : pos + alen]
            pos += alen
            if len(enc) > 2:
                enc = bytes((b ^ 0xFF) if idx % 3 == 0 else b for idx, b in enumerate(enc))
            dec = base64.b64decode(enc)
            args.append(dec.decode("utf-8", "replace"))
        cmds.append((cmd_id, args))
    return cmds


def get_story_hierarchy(story_id_str: str) -> Tuple[str, str]:
    """Matches StoryExtractor._get_story_Hierarchy in DaringTact-Tools."""
    if not story_id_str.isdigit() or len(story_id_str) < 7:
        return "Other", "Misc"

    first_digit = story_id_str[0]
    prefix_4 = int(story_id_str[:4])

    if first_digit == "2":
        chap_id = int(story_id_str[:4]) - 2000
        return "Main", f"Chapter_{chap_id}"
    elif first_digit == "1":
        return "Character", f"Unit_{prefix_4}"
    elif first_digit in ("5", "4"):
        return "Event", f"Event_{prefix_4}"
    elif first_digit == "3":
        return "Guild", f"Guild_{prefix_4}"
    else:
        return "Other", f"Group_{prefix_4}"


class ReTLMatcher:
    """
    Offline JP-Dump-to-PriconneRe-TL Matching Engine.
    Takes DaringTact JP Dumps (`dumped_master.json`, `dumped_const_text.json`,
    `dumped_stories/`, `dumped_ui_paths.json`) and matches them against
    `ImaterialC/PriconneRe-TL` to produce a clean native DaringTact `translations/` pack.
    """

    def __init__(
        self,
        dumps_dir: Path,
        translations_out: Path,
        retl_dir: Optional[Path] = None,
        reports_out: Optional[Path] = None,
    ):
        self.dumps_dir = Path(dumps_dir).resolve()
        self.translations_out = Path(translations_out).resolve()
        self.reports_out = Path(reports_out).resolve() if reports_out else (self.translations_out.parent / "reports")
        self.retl_dir = Path(retl_dir).resolve() if retl_dir else (Path(__file__).resolve().parent.parent / ".cache" / "PriconneRe-TL")

        # Dictionary stores
        self.unit_names: Dict[str, str] = {}
        self.master_map: Dict[str, str] = {}
        self.ui_map: Dict[str, str] = {}
        self.story_map: Dict[str, str] = {}
        self.global_map: Dict[str, str] = {}
        self.stripped_map: Dict[str, str] = {}

        # Regex & splitter stores
        self.regex_rules: List[CompiledRegexRule] = []
        self.rules_by_gram2: Dict[str, List[CompiledRegexRule]] = defaultdict(list)
        self.fallback_rules: List[CompiledRegexRule] = []

        # UI settings
        self.ui_settings: Dict[str, Dict[str, object]] = {}

        # Custom / Imported translation overrides
        self.custom_translations: Dict[str, Dict[str, object]] = {
            "movies": {},
            "stories": {},
            "synopses": {},
            "master": {},
            "const_text": {},
            "ui": {},
            "story": {},
        }

        # Missing translations collector
        self.missing_translations: Dict[str, object] = {
            "movies": defaultdict(list),
            "stories": defaultdict(list),
            "synopses": {},
            "master": defaultdict(list),
            "const_text": {},
            "ui": defaultdict(list),
        }

        # RedirectedResources path
        self.redirected_dir: Optional[Path] = None
        self.retl_commit: str = "unknown"

    def ensure_retl_repo(self) -> Path:
        if (self.retl_dir / ".git").is_dir():
            logger.info(f"Checking for daily upstream PriconneRe-TL updates in {self.retl_dir}...")
            try:
                pull_res = subprocess.run(
                    ["git", "-C", str(self.retl_dir), "pull", "--ff-only"],
                    capture_output=True,
                    text=True,
                    timeout=25,
                    check=False,
                )
                if pull_res.returncode == 0:
                    out_msg = pull_res.stdout.strip()
                    logger.info(f"PriconneRe-TL update check: {out_msg if out_msg else 'Up to date'}")
                else:
                    logger.warning(f"PriconneRe-TL pull notice: {pull_res.stderr.strip() or 'Continuing with cached copy.'}")
            except Exception as e:
                logger.warning(f"Could not reach upstream PriconneRe-TL repository ({e}). Using cached copy.")
        elif (self.retl_dir / "src" / "BepInEx" / "Translation" / "en" / "Text").is_dir():
            logger.info(f"Using existing PriconneRe-TL checkout at {self.retl_dir}")
        elif (self.retl_dir / "Text").is_dir():
            logger.info(f"Using existing PriconneRe-TL Text directory at {self.retl_dir}")
        else:
            logger.info(f"Cloning {PRICONNE_RETL_REPO_URL} into {self.retl_dir}...")
            self.retl_dir.parent.mkdir(parents=True, exist_ok=True)
            subprocess.run(
                ["git", "clone", "--depth", "1", PRICONNE_RETL_REPO_URL, str(self.retl_dir)],
                check=True,
            )

        # Resolve git commit SHA if available
        try:
            res = subprocess.run(
                ["git", "-C", str(self.retl_dir), "log", "-1", "--format=%h (%cd): %s", "--date=short"],
                capture_output=True,
                text=True,
                check=False,
            )
            if res.returncode == 0 and res.stdout.strip():
                self.retl_commit = res.stdout.strip()
                logger.info(f"PriconneRe-TL active commit: {self.retl_commit}")
            else:
                c_res = subprocess.run(
                    ["git", "-C", str(self.retl_dir), "rev-parse", "--short", "HEAD"],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if c_res.returncode == 0 and c_res.stdout.strip():
                    self.retl_commit = c_res.stdout.strip()
        except Exception:
            pass

        en_root = self.retl_dir / "src" / "BepInEx" / "Translation" / "en"
        if not (en_root / "Text").is_dir():
            if (self.retl_dir / "BepInEx" / "Translation" / "en" / "Text").is_dir():
                en_root = self.retl_dir / "BepInEx" / "Translation" / "en"
            elif (self.retl_dir / "Text").is_dir():
                en_root = self.retl_dir
            else:
                raise FileNotFoundError(f"Could not locate Translation/en/Text inside {self.retl_dir}")
        return en_root

    def _register_pair(self, target_map: Dict[str, str], jp: str, en: str) -> None:
        if has_unexpanded_backreferences(en):
            return
        if "{playername}" in jp:
            jp = jp.replace("{playername}", "{0}")
        if "{playername}" in en:
            en = en.replace("{playername}", "{0}")

        # Normalize dumper player names (Giovanni, G\niovanni, Yuuki) to {0}
        # Preserve unit name mapping ユウキ -> Yuuki and actress 悠木
        if jp.strip() != "ユウキ" and "悠木" not in jp:
            for pat in (r"G(?:\n|\\n)?iovanni", r"\bYuuki\b"):
                jp = re.sub(pat, "{0}", jp, flags=re.IGNORECASE)
                en = re.sub(pat, "{0}", en)
        norm_jp = normalize_newlines(jp)
        norm_en = normalize_newlines(en)
        flat_jp = norm_jp.replace("\n", "")
        target_map[jp] = norm_en
        target_map[norm_jp] = norm_en
        trimmed_jp = norm_jp.strip()
        trimmed_en = norm_en.strip()
        if trimmed_jp and trimmed_jp != norm_jp:
            target_map.setdefault(trimmed_jp, trimmed_en or norm_en)
        if flat_jp:
            target_map.setdefault(flat_jp, norm_en)
        self.global_map.setdefault(jp, norm_en)
        self.global_map.setdefault(norm_jp, norm_en)
        if trimmed_jp and trimmed_jp != norm_jp:
            self.global_map.setdefault(trimmed_jp, trimmed_en or norm_en)
        if flat_jp:
            self.global_map.setdefault(flat_jp, norm_en)

        stripped_jp = strip_ruby_and_tags(norm_jp)
        if stripped_jp and stripped_jp != norm_jp:
            stripped_en = strip_ruby_and_tags(norm_en)
            target_en = stripped_en if stripped_en else norm_en
            self.stripped_map.setdefault(stripped_jp, target_en)
            stripped_flat = stripped_jp.replace("\n", "")
            if stripped_flat:
                self.stripped_map.setdefault(stripped_flat, target_en)

    def load_retl_sources(self) -> None:
        en_root = self.ensure_retl_repo()
        text_dir = en_root / "Text"
        other_dir = en_root / "Other"
        red_dir = en_root / "RedirectedResources"
        if red_dir.is_dir():
            self.redirected_dir = red_dir

        for resizer_name in ("_01.resizer.txt", "_02.resizer.txt"):
            rpath = text_dir / resizer_name
            if rpath.is_file():
                parse_resizer_file(rpath, self.ui_settings)
            elif other_dir.is_dir() and (other_dir / resizer_name).is_file():
                parse_resizer_file(other_dir / resizer_name, self.ui_settings)

        raw_regex_entries: List[Tuple[str, str, bool]] = []
        seen_regex: Set[Tuple[str, bool]] = set()

        for dirpath, dirnames, filenames in os.walk(text_dir):
            dirnames.sort()
            filenames.sort()
            rel_dir = os.path.relpath(dirpath, text_dir)
            top_cat = rel_dir.split(os.sep)[0] if rel_dir != "." else "<root>"

            for fn in filenames:
                if not fn.endswith(".txt") or fn in IGNORE_TEXT_FILES:
                    continue
                if fn.endswith(".resizer.txt") or fn.endswith(".font.txt"):
                    continue

                fpath = Path(dirpath) / fn
                with open(fpath, "r", encoding="utf-8-sig", errors="replace") as fp:
                    lines = fp.readlines()

                idx = 0
                while idx < len(lines):
                    raw_line = lines[idx].rstrip("\r\n")
                    line = raw_line.strip()
                    idx += 1
                    if not line or line.startswith("//") or line.startswith("#"):
                        continue
                    if line.startswith("---") and line.endswith("---"):
                        continue

                    if line.startswith("r:") or line.startswith("sr:"):
                        is_sr = line.startswith("sr:")
                        rest = line[3 if is_sr else 2 :].strip()

                        if rest.startswith('"') and split_quoted_assignment(rest) is None:
                            combined = rest
                            lookahead = idx
                            while lookahead < len(lines) and lookahead < idx + 8:
                                combined += "\n" + lines[lookahead].strip()
                                lookahead += 1
                                if split_quoted_assignment(combined) is not None:
                                    rest = combined
                                    idx = lookahead
                                    break

                        if not rest.startswith('"') and not rest.startswith("^") and "(" not in rest and "[" not in rest:
                            line = rest
                            raw_line = rest
                        else:
                            parsed_rx = split_quoted_assignment(rest)
                            if parsed_rx is None:
                                continue
                            pat, repl = parsed_rx
                            repl = repl.replace(r"\"", '"').replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
                            if (
                                "Re:TL" in repl
                                or "🌸" in repl
                                or pat.startswith("^Ver")
                                or any(w in repl for w in WATERMARK_SUBSTRINGS)
                            ):
                                continue
                            norm_pat, norm_repl = normalize_dotnet_named_groups(pat, repl)
                            # Fix upstream Mission/Title.txt swapped chapter ($2) / episode ($3) capture order
                            if top_cat == "Mission" and fn == "Title.txt" and "episode $2 chapter $3" in norm_repl:
                                norm_repl = norm_repl.replace("episode $2 chapter $3", "chapter $2 episode $3")
                            sig = (norm_pat, is_sr)
                            if sig not in seen_regex:
                                seen_regex.add(sig)
                                raw_regex_entries.append((norm_pat, norm_repl, is_sr))

                            # Convert safe regexes with simple capture groups into {0} templates
                            for jp_tpl, en_tpl in convert_safe_regex_to_template(norm_pat, norm_repl):
                                self._register_pair(self.ui_map, jp_tpl, en_tpl)
                                stripped_jp = strip_ruby_and_tags(jp_tpl)
                                if stripped_jp and stripped_jp != jp_tpl:
                                    stripped_en = strip_ruby_and_tags(en_tpl)
                                    self._register_pair(self.ui_map, stripped_jp, stripped_en if stripped_en else en_tpl)
                            continue

                    if "=" not in raw_line:
                        continue

                    eq_split = split_unescaped_equals(raw_line)
                    if eq_split is None:
                        continue
                    raw_k, raw_v = eq_split
                    raw_k_strip = raw_k.strip()
                    raw_v_strip = raw_v.strip()

                    if raw_k_strip.startswith("/") and "changefontsize" in raw_v_strip.lower():
                        norm_p = normalize_hierarchy_path(raw_k_strip)
                        if norm_p:
                            m_sz = re.search(r"ChangeFontSize\(\s*(\d+)\s*\)", raw_v_strip, re.IGNORECASE)
                            if m_sz:
                                self.ui_settings.setdefault(norm_p, {})["font_size"] = int(m_sz.group(1))
                        continue

                    key = unescape_bepinex_str(raw_k_strip)
                    val = unescape_bepinex_str(raw_v_strip)
                    if not key or not val or not val.strip():
                        continue
                    if any(w in val for w in WATERMARK_SUBSTRINGS):
                        continue
                    if top_cat == "GuildHouse" and "$1" in val:
                        val = val.replace("$1", "Big Brother")
                    if has_unexpanded_backreferences(val):
                        continue

                    fn_lower = fn.lower()
                    is_bond_file = ("bond" in fn_lower or "memor" in fn_lower or "love" in fn_lower)
                    is_char_dialogue = (top_cat == "Character" and not fn[:1].isdigit() and "tempspskill" not in fn_lower)
                    if is_bond_file or is_char_dialogue:
                        val = wrap_bond_dialogue_text(val, width=45)

                    if "sum" in fn_lower or fn == "StorySum_Card.txt":
                        pairs = expand_story_sum_variants(key, val)
                    else:
                        pairs = [(key, val)]

                    for k_reg, v_reg in pairs:
                        if top_cat in MASTER_CATEGORIES:
                            self._register_pair(self.master_map, k_reg, v_reg)
                            if is_char_dialogue:
                                self._register_pair(self.ui_map, k_reg, v_reg)
                        elif top_cat in STORY_CATEGORIES:
                            self._register_pair(self.story_map, k_reg, v_reg)
                            if top_cat == "GuildHouse":
                                self._register_pair(self.master_map, k_reg, v_reg)
                            if (
                                fn in DUAL_STORY_MASTER_UI_FILES
                                or "sum" in fn_lower
                                or "titlecards" in fn_lower
                                or is_bond_file
                            ):
                                self._register_pair(self.master_map, k_reg, v_reg)
                                self._register_pair(self.ui_map, k_reg, v_reg)
                        else:
                            self._register_pair(self.ui_map, k_reg, v_reg)
                            if top_cat in DUAL_MASTER_UI_CATEGORIES or fn in DUAL_MASTER_UI_FILES:
                                self._register_pair(self.master_map, k_reg, v_reg)
                            if top_cat == "Caravan":
                                self._register_pair(self.story_map, k_reg, v_reg)

        # Parse Other/unit_names.txt
        if other_dir.is_dir():
            unit_file = other_dir / "unit_names.txt"
            if unit_file.is_file():
                seen_units: Dict[str, str] = {}
                with open(unit_file, "r", encoding="utf-8-sig", errors="replace") as fp:
                    for raw_line in fp:
                        line = raw_line.strip()
                        if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
                            continue
                        sp = split_unescaped_equals(line)
                        if sp is None:
                            continue
                        jp_key, rhs = sp
                        jp_key = jp_key.strip()
                        tokens = [t.strip() for t in rhs.split(";") if t.strip()]
                        if not jp_key or not tokens:
                            continue
                        chosen = tokens[0]
                        if len(chosen) <= 6 and chosen.isupper() and len(tokens) > 1:
                            candidates = [t for t in tokens if len(t) > 3 and not (t.isupper() and len(t) <= 6)]
                            if candidates:
                                with_details = [c for c in candidates if "(" in c or " " in c]
                                chosen = with_details[0] if with_details else candidates[0]
                        if chosen == "Little GuidanceKokkoro":
                            chosen = "Kokkoro (Little Guidance)"
                        chosen = unescape_bepinex_str(chosen)
                        if jp_key in seen_units:
                            prev = seen_units[jp_key]
                            if ("（" in jp_key or "(" in jp_key) and "(" not in prev and "(" in chosen:
                                seen_units[jp_key] = chosen
                            continue
                        seen_units[jp_key] = chosen

                for jp_k, en_n in seen_units.items():
                    self.unit_names[jp_k] = en_n
                    self._register_pair(self.master_map, jp_k, en_n)
                    self._register_pair(self.story_map, jp_k, en_n)

        for jp_k, en_v in CAUTION_TEXTS.items():
            if not en_v.strip():
                continue
            self._register_pair(self.ui_map, jp_k, en_v)

        for jp_k, en_v in BUILTIN_STORY_TEXTS.items():
            self._register_pair(self.story_map, jp_k, en_v)

        for jp_k, en_v in BUILTIN_STORY_CHAPTER_TITLES.items():
            self._register_pair(self.master_map, jp_k, en_v)
            self._register_pair(self.ui_map, jp_k, en_v)

        for jp_k, en_v in BUILTIN_GUILDHOUSE_COMMENTS.items():
            self._register_pair(self.master_map, jp_k, en_v)
            self._register_pair(self.story_map, jp_k, en_v)

        for p_key, rule in BUILTIN_UI_SETTINGS.items():
            merged = dict(self.ui_settings.get(p_key, {}))
            merged.update(rule)
            self.ui_settings[p_key] = merged

        # Sort r: rules before sr: splitter rules and compile with 2-gram prefilter index
        raw_regex_entries.sort(key=lambda item: (1 if item[2] else 0))
        for pat_str, repl_str, is_sr in raw_regex_entries:
            flags = re.DOTALL if is_sr else 0
            try:
                compiled = re.compile(pat_str, flags)
            except re.error:
                continue
            prefilter = extract_mandatory_prefilter(pat_str)
            rule_obj = CompiledRegexRule(pat_str, compiled, repl_str, is_sr, prefilter)
            self.regex_rules.append(rule_obj)
            if len(prefilter) >= 2:
                self.rules_by_gram2[prefilter[:2]].append(rule_obj)
            else:
                self.fallback_rules.append(rule_obj)

        logger.info(
            f"Loaded PriconneRe-TL ({self.retl_commit}): "
            f"{len(self.global_map)} static pairs, {len(self.regex_rules)} compiled regex rules "
            f"({len(self.fallback_rules)} unindexed fallback rules)."
        )

    def lookup_static(
        self,
        jp_text: str,
        primary_map: Optional[Dict[str, str]] = None,
    ) -> Optional[str]:
        if not jp_text:
            return None
        norm_jp = normalize_newlines(jp_text)
        flat_jp = norm_jp.replace("\n", "")

        if primary_map:
            if jp_text in primary_map:
                return primary_map[jp_text]
            if norm_jp in primary_map:
                return primary_map[norm_jp]
            if flat_jp in primary_map:
                return primary_map[flat_jp]

        if jp_text in self.global_map:
            return self.global_map[jp_text]
        if norm_jp in self.global_map:
            return self.global_map[norm_jp]
        if flat_jp in self.global_map:
            return self.global_map[flat_jp]

        stripped = strip_ruby_and_tags(norm_jp)
        if stripped and stripped != norm_jp:
            stripped_flat = stripped.replace("\n", "")
            if primary_map:
                if stripped in primary_map:
                    return primary_map[stripped]
                if stripped_flat in primary_map:
                    return primary_map[stripped_flat]
            if stripped in self.global_map:
                return self.global_map[stripped]
            if stripped_flat in self.global_map:
                return self.global_map[stripped_flat]
            if stripped in self.stripped_map:
                return self.stripped_map[stripped]
            if stripped_flat in self.stripped_map:
                return self.stripped_map[stripped_flat]

        return None

    def _expand_dotnet_replacement(
        self,
        match: re.Match,
        replacement: str,
        is_splitter: bool,
        primary_map: Optional[Dict[str, str]],
        depth: int,
    ) -> Optional[str]:
        groups = match.groups()
        translated_groups: List[str] = []

        if is_splitter:
            any_group_translated = False
            any_jp_group = False
            for g in groups:
                if g is None or g == "":
                    translated_groups.append("")
                    continue
                if has_kana_or_kanji(g):
                    any_jp_group = True
                    tr = self.translate_string(g, primary_map=primary_map, allow_regex=(depth < 2), _depth=depth + 1)
                    if tr and tr != g and not has_kana_or_kanji(tr):
                        translated_groups.append(tr)
                        any_group_translated = True
                    else:
                        return None
                else:
                    translated_groups.append(g)
            if any_jp_group and not any_group_translated:
                return None
        else:
            for g in groups:
                translated_groups.append(g if g is not None else "")

        def _repl_fn(m: re.Match) -> str:
            g_braced, g_num, g_dollar, g_amp = m.groups()
            if g_dollar is not None:
                return "$"
            if g_amp is not None:
                return match.group(0)
            idx_str = g_braced if g_braced is not None else g_num
            idx = int(idx_str)
            if idx == 0:
                return match.group(0)
            if 1 <= idx <= len(translated_groups):
                return translated_groups[idx - 1]
            return ""

        return _RE_BACKREF.sub(_repl_fn, replacement)

    def _run_regex_pass(
        self,
        norm: str,
        primary_map: Optional[Dict[str, str]],
        _depth: int,
    ) -> Optional[str]:
        if len(norm) < 2:
            return None

        candidate_rules: List[CompiledRegexRule] = []
        seen_ids: Set[int] = set()
        for i in range(len(norm) - 1):
            gram = norm[i : i + 2]
            bucket = self.rules_by_gram2.get(gram)
            if bucket:
                for r in bucket:
                    rid = id(r)
                    if rid not in seen_ids and r.prefilter in norm:
                        seen_ids.add(rid)
                        candidate_rules.append(r)

        for r in self.fallback_rules:
            if not r.prefilter or r.prefilter in norm:
                candidate_rules.append(r)

        if not candidate_rules:
            return None

        candidate_rules.sort(key=lambda r: (1 if r.is_splitter else 0))

        cur = norm
        changed = False
        for rule in candidate_rules:
            m = rule.regex.search(cur)
            if not m:
                continue
            if rule.is_splitter:
                expanded = self._expand_dotnet_replacement(m, rule.replacement, True, primary_map, _depth)
                if expanded is not None and expanded != cur:
                    cur = cur[: m.start()] + expanded + cur[m.end() :]
                    changed = True
                    if not has_kana_or_kanji(cur):
                        break
            else:
                pos = 0
                pieces: List[str] = []
                rule_matched = False
                while pos <= len(cur):
                    m_sub = rule.regex.search(cur, pos)
                    if not m_sub:
                        pieces.append(cur[pos:])
                        break
                    expanded = self._expand_dotnet_replacement(m_sub, rule.replacement, False, primary_map, _depth)
                    if expanded is None:
                        pieces.append(cur[pos:])
                        break
                    pieces.append(cur[pos : m_sub.start()])
                    pieces.append(expanded)
                    rule_matched = True
                    if m_sub.end() == m_sub.start():
                        if m_sub.end() < len(cur):
                            pieces.append(cur[m_sub.end()])
                        pos = m_sub.end() + 1
                    else:
                        pos = m_sub.end()
                if rule_matched:
                    new_cur = "".join(pieces)
                    if new_cur != cur:
                        cur = new_cur
                        changed = True
                        if not has_kana_or_kanji(cur):
                            break

        if changed and cur != norm:
            final_static = self.lookup_static(cur, primary_map)
            res = final_static if final_static else cur
            if not has_kana_or_kanji(res):
                return res
        return None

    def apply_offline_regex(
        self,
        jp_text: str,
        primary_map: Optional[Dict[str, str]] = None,
        _depth: int = 0,
    ) -> Optional[str]:
        norm = normalize_newlines(jp_text)
        res = self._run_regex_pass(norm, primary_map, _depth)
        if res is not None:
            return res
        if "\n" in norm:
            flat = norm.replace("\n", "")
            return self._run_regex_pass(flat, primary_map, _depth)
        return None

    def translate_string(
        self,
        jp_text: str,
        primary_map: Optional[Dict[str, str]] = None,
        allow_regex: bool = True,
        _depth: int = 0,
    ) -> Optional[str]:
        if not jp_text:
            return None

        static_hit = self.lookup_static(jp_text, primary_map=primary_map)
        if static_hit is not None:
            return static_hit

        if allow_regex:
            rx_hit = self.apply_offline_regex(jp_text, primary_map=primary_map, _depth=_depth)
            if rx_hit is not None:
                return rx_hit

        return None

    # -----------------------------------------------------------------------
    # 1. MasterDB Matching (dumped_master.json -> translations/master.json)
    # -----------------------------------------------------------------------
    def build_master_translations(self) -> Tuple[int, int, Set[str]]:
        master_dump_path = self.dumps_dir / "dumped_master.json"
        if not master_dump_path.is_file():
            logger.info("dumped_master.json not found in Dumps/; running MasterExtractor automatically...")
            from extractors.master_extractor import MasterExtractor

            MasterExtractor(self.dumps_dir).extract_all()

        if not master_dump_path.is_file():
            logger.warning("Could not find or generate dumped_master.json; skipping master.json.")
            return 0, 0, set()

        with open(master_dump_path, "r", encoding="utf-8") as fp:
            dumped_master: Dict[str, Dict[str, Dict[str, str]]] = json.load(fp)

        master_out: Dict[str, Dict[str, Dict[str, str]]] = {}
        matched_jp: Set[str] = set()
        translate_cache: Dict[str, Optional[str]] = {}
        total_entries = 0
        translated_entries = 0

        # GuildHouse normalization indices for room_unit_comments (Feature 18)
        def norm_ws(s: str) -> str:
            s = s.replace("\r\n", "\n").replace("\r", "\n")
            lines = [re.sub(r"[ \t　]+", " ", l).strip() for l in s.split("\n")]
            return "\n".join([l for l in lines if l])

        def flat_ws(s: str) -> str:
            return re.sub(r"[\s　]+", "", s)

        def norm_punct(s: str) -> str:
            return norm_ws(s).replace("……", "…").replace("...", "…").replace("！", "!").replace("？", "?")

        def flat_punct(s: str) -> str:
            return flat_ws(s).replace("……", "…").replace("...", "…").replace("！", "!").replace("？", "?")

        gh_entries: Dict[str, str] = {}
        if self.retl_dir:
            gh_dir = self.retl_dir / "src" / "BepInEx" / "Translation" / "en" / "Text" / "GuildHouse"
            if gh_dir.is_dir():
                for root, dirs, files in os.walk(gh_dir):
                    for f in sorted(files):
                        if f.endswith(".txt"):
                            p = os.path.join(root, f)
                            with open(p, "r", encoding="utf-8-sig", errors="replace") as fp:
                                for line in fp:
                                    line = line.strip()
                                    if "=" in line and not line.startswith("//") and not line.startswith("#"):
                                        sp = split_unescaped_equals(line)
                                        if sp is None:
                                            continue
                                        k, v = sp
                                        k = unescape_bepinex_str(k.strip())
                                        v = unescape_bepinex_str(v.strip())
                                        if k and v:
                                            if "$1" in v:
                                                v = v.replace("$1", "Big Brother")
                                            gh_entries[k] = v

        gh_norm = {norm_ws(k): v for k, v in gh_entries.items()}
        gh_flat = {flat_ws(k): v for k, v in gh_entries.items()}
        gh_norm_p = {norm_punct(k): v for k, v in gh_entries.items()}
        gh_flat_p = {flat_punct(k): v for k, v in gh_entries.items()}

        sm_norm = {norm_ws(k): v for k, v in self.story_map.items()}
        sm_flat = {flat_ws(k): v for k, v in self.story_map.items()}
        sm_norm_p = {norm_punct(k): v for k, v in self.story_map.items()}
        sm_flat_p = {flat_punct(k): v for k, v in self.story_map.items()}

        um_norm = {norm_ws(k): v for k, v in self.ui_map.items()}
        um_flat = {flat_ws(k): v for k, v in self.ui_map.items()}
        um_norm_p = {norm_punct(k): v for k, v in self.ui_map.items()}
        um_flat_p = {flat_punct(k): v for k, v in self.ui_map.items()}

        for table_name, rows in dumped_master.items():
            if not isinstance(rows, dict):
                continue
            is_unit_table = "unit" in table_name or "chara" in table_name
            table_out: Dict[str, Dict[str, str]] = {}

            for row_key, cols in rows.items():
                if not isinstance(cols, dict):
                    continue
                row_out: Dict[str, str] = {}
                for col_idx, jp_val in cols.items():
                    if not isinstance(jp_val, str) or not jp_val:
                        continue
                    total_entries += 1

                    if table_name in ("room_unit_comments", "unit_comments", "character_love_rankup_text"):
                        jp = unescape_bepinex_str(jp_val)
                        en_val = None
                        if table_name == "character_love_rankup_text" and str(col_idx) == "1" and jp in self.unit_names:
                            en_val = self.unit_names[jp]
                        if not en_val:
                            en_val = (
                                gh_entries.get(jp)
                                or gh_norm.get(norm_ws(jp))
                                or gh_flat.get(flat_ws(jp))
                                or gh_norm_p.get(norm_punct(jp))
                                or gh_flat_p.get(flat_punct(jp))
                                or self.story_map.get(jp)
                                or sm_norm.get(norm_ws(jp))
                                or sm_flat.get(flat_ws(jp))
                                or sm_norm_p.get(norm_punct(jp))
                                or sm_flat_p.get(flat_punct(jp))
                                or self.ui_map.get(jp)
                                or um_norm.get(norm_ws(jp))
                                or um_flat.get(flat_ws(jp))
                                or um_norm_p.get(norm_punct(jp))
                                or um_flat_p.get(flat_punct(jp))
                                or self.translate_string(jp_val, primary_map=self.master_map, allow_regex=True)
                                or self.translate_string(jp, primary_map=self.master_map, allow_regex=True)
                            )
                        if en_val and "$1" in en_val:
                            en_val = en_val.replace("$1", "Big Brother")
                    elif table_name == "story_data" and "_" in jp_val:
                        prefix, detail = jp_val.split("_", 1)
                        detail_clean = detail.strip().rstrip("\u3000")
                        en_prefix = (
                            translate_story_heading(prefix)
                            or self.translate_string(prefix, primary_map=self.master_map, allow_regex=True)
                            or prefix
                        )
                        en_detail = (
                            self.master_map.get(detail)
                            or self.master_map.get(detail_clean)
                            or self.translate_string(detail_clean, primary_map=self.master_map, allow_regex=True)
                            or detail
                        )
                        if en_prefix != prefix or en_detail != detail:
                            en_val = f"{en_prefix}_{en_detail}"
                        else:
                            en_val = None
                    elif table_name == "story_detail":
                        heading_hit = translate_story_heading(jp_val)
                        if heading_hit:
                            en_val = heading_hit
                        else:
                            jp_trimmed = jp_val.strip().rstrip("\u3000")
                            en_val = (
                                self.story_map.get(jp_val)
                                or self.master_map.get(jp_val)
                                or self.translate_string(jp_val, primary_map=self.story_map, allow_regex=True)
                                or self.translate_string(jp_val, primary_map=self.master_map, allow_regex=True)
                            )
                            if (not en_val or en_val == jp_val) and jp_trimmed and jp_trimmed != jp_val:
                                en_val = (
                                    self.story_map.get(jp_trimmed)
                                    or self.master_map.get(jp_trimmed)
                                    or self.translate_string(jp_trimmed, primary_map=self.story_map, allow_regex=True)
                                    or self.translate_string(jp_trimmed, primary_map=self.master_map, allow_regex=True)
                                )
                            if en_val and (has_unexpanded_backreferences(en_val) or not validate_placeholder_parity(jp_val, en_val)):
                                en_val = None
                    elif is_unit_table and jp_val in self.unit_names:
                        en_val = self.unit_names[jp_val]
                    elif jp_val in translate_cache:
                        en_val = translate_cache[jp_val]
                    else:
                        en_val = self.translate_string(jp_val, primary_map=self.master_map, allow_regex=True)
                        if en_val and (has_unexpanded_backreferences(en_val) or not validate_placeholder_parity(jp_val, en_val)):
                            en_val = None
                        translate_cache[jp_val] = en_val

                    custom_key = f"{table_name}_{row_key}_{col_idx}"
                    if custom_key in self.custom_translations.get("master", {}):
                        en_val = str(self.custom_translations["master"][custom_key])
                    elif table_name == "story_detail":
                        syn_key = f"{row_key}_{col_idx}"
                        if syn_key in self.custom_translations.get("synopses", {}):
                            en_val = str(self.custom_translations["synopses"][syn_key])
                        elif str(row_key) in self.custom_translations.get("synopses", {}):
                            en_val = str(self.custom_translations["synopses"][str(row_key)])

                    if en_val and en_val != jp_val:
                        if has_unexpanded_backreferences(en_val) or not validate_placeholder_parity(jp_val, en_val):
                            continue
                        row_out[str(col_idx)] = en_val
                        matched_jp.add(jp_val)
                        matched_jp.add(normalize_newlines(jp_val))
                        translated_entries += 1
                    elif has_kana_or_kanji(jp_val) and not is_short_or_kana_row(jp_val):
                        if table_name == "story_detail":
                            syn_key = f"{row_key}_{col_idx}"
                            self.missing_translations["synopses"][syn_key] = {
                                "story_id": str(row_key),
                                "table": table_name,
                                "col": col_idx,
                                "jp": jp_val,
                                "en": "",
                            }
                        else:
                            self.missing_translations["master"][table_name].append({
                                "id": str(row_key),
                                "col": col_idx,
                                "jp": jp_val,
                                "en": "",
                            })

                if row_out:
                    table_out[str(row_key)] = row_out

            if table_out:
                master_out[table_name] = table_out

        out_path = self.translations_out / "master.json"
        self.translations_out.mkdir(parents=True, exist_ok=True)
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(master_out, fp, ensure_ascii=False, indent=2)

        logger.info(
            f"MasterDB Matcher: translated {translated_entries}/{total_entries} entries across "
            f"{len(master_out)} tables -> {out_path}"
        )
        return len(master_out), translated_entries, matched_jp

    # -----------------------------------------------------------------------
    # 2. ConstText Matching (dumped_const_text.json -> translations/const_text.json)
    # -----------------------------------------------------------------------
    def build_const_text_translations(self) -> Tuple[int, Set[str]]:
        const_out: Dict[str, str] = dict(BUILTIN_CONST_TEXT)
        matched_jp: Set[str] = set()

        const_dump_path = self.dumps_dir / "dumped_const_text.json"
        if const_dump_path.is_file():
            with open(const_dump_path, "r", encoding="utf-8") as fp:
                dumped_const: Dict[str, str] = json.load(fp)

            for text_id_str, jp_val in dumped_const.items():
                try:
                    tid = int(text_id_str)
                except ValueError:
                    continue
                if tid in COLLATION_TEXT_IDS or tid in KANA_ROW_TEXT_IDS or not jp_val:
                    continue
                if text_id_str in const_out:
                    matched_jp.add(jp_val)
                    matched_jp.add(normalize_newlines(jp_val))
                    continue

                # Skip 1-character counters and kana row headers from generic translation
                if is_short_or_kana_row(jp_val):
                    continue

                custom_en = self.custom_translations.get("const_text", {}).get(text_id_str)
                if custom_en:
                    en_val = str(custom_en)
                else:
                    en_val = self.translate_string(jp_val, primary_map=self.ui_map, allow_regex=True)

                if not en_val or en_val == jp_val:
                    if has_kana_or_kanji(jp_val) and not is_short_or_kana_row(jp_val):
                        self.missing_translations["const_text"][text_id_str] = {
                            "jp": jp_val,
                            "en": "",
                        }
                    continue

                # Reject unexpanded regex backreferences ($1..$9, ${...})
                if has_unexpanded_backreferences(en_val):
                    continue

                # Reject blank or whitespace-only strings
                if not en_val.strip():
                    continue

                # Enforce placeholder parity between Japanese and English
                if not validate_placeholder_parity(jp_val, en_val):
                    continue

                const_out[text_id_str] = en_val
                matched_jp.add(jp_val)
                matched_jp.add(normalize_newlines(jp_val))

        out_path = self.translations_out / "const_text.json"
        self.translations_out.mkdir(parents=True, exist_ok=True)
        # Filter out any blank/whitespace-only placeholder spacer strings
        sorted_const = {k: const_out[k] for k in sorted(const_out.keys(), key=lambda x: int(x) if x.lstrip("-").isdigit() else 0) if const_out[k].strip()}
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(sorted_const, fp, ensure_ascii=False, indent=2)

        logger.info(f"ConstText Matcher: wrote {len(sorted_const)} integer ID entries -> {out_path}")
        return len(sorted_const), matched_jp

    # -----------------------------------------------------------------------
    # 3. Story Timelines (dumped_stories/ + RedirectedResources/ -> translations/stories/)
    # -----------------------------------------------------------------------
    def _extract_redirected_story_bundle(self, bundle_path: Path, story_id_str: str) -> Optional[Dict[str, object]]:
        stem = f"storydata_{story_id_str}"
        sf = unpack_unityfs_primary_node(bundle_path)
        raw_script = extract_textasset_script_bytes(sf, stem)
        if not raw_script:
            return None
        cmds = parse_priconne_story_commands(raw_script)

        title = "Unknown Title"
        blocks: List[Dict[str, object]] = []
        in_page = False
        cur_speaker = ""
        cur_text = ""
        cur_choices: List[str] = []

        def flush_page() -> None:
            nonlocal in_page, cur_speaker, cur_text, cur_choices
            if not in_page:
                return
            clean_name = sanitize_english_for_story_timeline(cur_speaker.strip().replace("{playername}", "{0}"))
            clean_text = sanitize_english_for_story_timeline(normalize_story_newlines(cur_text.replace("{playername}", "{0}")))
            clean_choices = [sanitize_english_for_story_timeline(normalize_story_newlines(c.replace("{playername}", "{0}")).strip()) for c in cur_choices]
            blocks.append(
                {
                    "name": clean_name,
                    "text": clean_text,
                    "choice_data_list": clean_choices,
                }
            )
            in_page = False
            cur_speaker = ""
            cur_text = ""
            cur_choices = []

        for cmd_id, args in cmds:
            if cmd_id == 0 and args:  # TITLE
                t = args[0].strip().replace("{playername}", "{0}")
                if t and title == "Unknown Title":
                    title = sanitize_english_for_story_timeline(t)
            elif cmd_id == 6:  # PRINT
                speaker = args[0] if len(args) > 0 else ""
                text = args[1] if len(args) > 1 else ""
                if in_page and cur_speaker == speaker:
                    if text:
                        cur_text += text
                else:
                    if in_page:
                        flush_page()
                    in_page = True
                    cur_speaker = speaker
                    cur_text = text
                    cur_choices = []
            elif cmd_id == 11 and args:  # CHOICE
                ch = args[0].replace("{playername}", "{0}")
                if in_page:
                    cur_choices.append(ch)
                elif blocks:
                    blocks[-1]["choice_data_list"].append(sanitize_english_for_story_timeline(normalize_story_newlines(ch).strip()))
            elif cmd_id in (7, 10, 104):  # TAG / TOUCH / TOUCH_TO_START
                if in_page:
                    flush_page()

        if in_page:
            flush_page()

        if not blocks:
            return None
        return {
            "title": title,
            "text_block_list": blocks,
        }

    def build_story_translations(self) -> int:
        stories_out_dir = self.translations_out / "stories"
        if stories_out_dir.is_dir():
            shutil.rmtree(stories_out_dir)
        stories_out_dir.mkdir(parents=True, exist_ok=True)

        redirected_bundles: Dict[str, Path] = {}
        if self.redirected_dir and self.redirected_dir.is_dir():
            for dp, _, fns in os.walk(self.redirected_dir):
                for fn in fns:
                    if fn.startswith("storydata_") and fn.endswith(".unity3d") and not fn.startswith("storydata_movie_"):
                        sid = fn[len("storydata_") : -len(".unity3d")]
                        if sid.isdigit():
                            redirected_bundles[sid] = Path(dp) / fn

        written_story_ids: Set[str] = set()
        total_written = 0

        # Pass 1: Translate dumped_stories/<Group>/<Chapter>/storytimeline_<id>.json
        dumped_stories_dir = self.dumps_dir / "dumped_stories"
        if dumped_stories_dir.is_dir():
            for dp, _, fns in os.walk(dumped_stories_dir):
                for fn in sorted(fns):
                    if not (fn.startswith("storytimeline_") and fn.endswith(".json")):
                        continue
                    sid = fn[len("storytimeline_") : -len(".json")]
                    if not sid.isdigit():
                        continue
                    if sid in written_story_ids or str(int(sid)) in written_story_ids:
                        continue

                    group_folder, sub_folder = get_story_hierarchy(sid)
                    out_file = stories_out_dir / group_folder / sub_folder / f"storytimeline_{sid}.json"

                    # If RedirectedResources has a pre-translated bundle for this story, extract & align
                    bpath = redirected_bundles.get(sid) or redirected_bundles.get(sid.zfill(7))
                    if bpath:
                        try:
                            extracted = self._extract_redirected_story_bundle(bpath, sid)
                            if extracted:
                                # Align with dumped JP blocks if available to inject orig_name and orig_text
                                try:
                                    with open(Path(dp) / fn, "r", encoding="utf-8") as fp:
                                        dumped_tl = json.load(fp)
                                    dumped_blocks = dumped_tl.get("text_block_list", []) if isinstance(dumped_tl, dict) else []
                                    ext_blocks = extracted.get("text_block_list", [])
                                    if isinstance(dumped_blocks, list) and isinstance(ext_blocks, list) and len(dumped_blocks) == len(ext_blocks):
                                        for d_blk, e_blk in zip(dumped_blocks, ext_blocks):
                                            if isinstance(d_blk, dict) and isinstance(e_blk, dict):
                                                d_name = d_blk.get("name")
                                                d_text = d_blk.get("text")
                                                if d_name:
                                                    e_blk["orig_name"] = d_name
                                                if d_text:
                                                    e_blk["orig_text"] = d_text
                                except Exception:
                                    pass

                                out_file.parent.mkdir(parents=True, exist_ok=True)
                                with open(out_file, "w", encoding="utf-8") as fp:
                                    json.dump(extracted, fp, ensure_ascii=False, indent=2)
                                written_story_ids.add(sid)
                                written_story_ids.add(str(int(sid)))
                                total_written += 1
                                continue
                        except Exception:
                            pass

                    # Otherwise match block-by-block against PriconneRe-TL dictionaries
                    try:
                        with open(Path(dp) / fn, "r", encoding="utf-8") as fp:
                            dumped_tl = json.load(fp)
                    except Exception:
                        continue

                    blocks_in = dumped_tl.get("text_block_list", [])
                    if not isinstance(blocks_in, list) or not blocks_in:
                        continue

                    any_dialogue_translated = False
                    orig_title = dumped_tl.get("title", "")
                    tr_title = (
                        translate_story_heading(orig_title)
                        or (self.translate_string(orig_title, primary_map=self.story_map, allow_regex=True) if orig_title else None)
                    )
                    final_title = sanitize_english_for_story_timeline(tr_title) if tr_title else orig_title

                    blocks_out: List[Dict[str, object]] = []
                    for blk_idx, blk in enumerate(blocks_in):
                        if not isinstance(blk, dict):
                            continue
                        orig_name = blk.get("name", "")
                        orig_text = blk.get("text", "")
                        orig_choices = blk.get("choice_data_list", [])

                        lookup_name = orig_name.replace("{playername}", "{0}")
                        lookup_text = orig_text.replace("{playername}", "{0}")

                        story_custom_key = f"{sid}_{blk_idx}"
                        custom_tr = self.custom_translations.get("stories", {}).get(story_custom_key)
                        if custom_tr and str(custom_tr).strip():
                            tr_text = str(custom_tr).strip()
                        else:
                            tr_text = self.translate_string(lookup_text, primary_map=self.story_map, allow_regex=True)

                        tr_name = self.unit_names.get(lookup_name) or self.translate_string(
                            lookup_name, primary_map=self.story_map, allow_regex=False
                        )

                        is_text_translated = bool(tr_text and tr_text != lookup_text)
                        if is_text_translated:
                            any_dialogue_translated = True
                        elif has_kana_or_kanji(orig_text):
                            self.missing_translations["stories"][sid].append({
                                "index": blk_idx,
                                "speaker": orig_name,
                                "jp": orig_text,
                                "en": "",
                            })

                        choices_out: List[str] = []
                        if isinstance(orig_choices, list):
                            for ch in orig_choices:
                                lookup_ch = ch.replace("{playername}", "{0}")
                                tr_ch = self.translate_string(lookup_ch, primary_map=self.story_map, allow_regex=True)
                                if tr_ch and tr_ch != lookup_ch:
                                    any_dialogue_translated = True
                                    choices_out.append(sanitize_english_for_story_timeline(tr_ch))
                                else:
                                    choices_out.append(ch)

                        # Prevent asymmetric name translation when dialogue text is untranslated
                        final_block_name = (
                            sanitize_english_for_story_timeline(tr_name)
                            if (tr_name and is_text_translated)
                            else orig_name
                        )
                        final_block_text = sanitize_english_for_story_timeline(tr_text) if is_text_translated else orig_text

                        block_dict: Dict[str, object] = {
                            "name": final_block_name,
                            "text": final_block_text,
                            "choice_data_list": choices_out,
                        }
                        if orig_name:
                            block_dict["orig_name"] = orig_name
                        if orig_text:
                            block_dict["orig_text"] = orig_text
                        blocks_out.append(block_dict)

                    if any_dialogue_translated:
                        out_file.parent.mkdir(parents=True, exist_ok=True)
                        with open(out_file, "w", encoding="utf-8") as fp:
                            json.dump(
                                {"title": final_title, "text_block_list": blocks_out},
                                fp,
                                ensure_ascii=False,
                                indent=2,
                            )
                        written_story_ids.add(sid)
                        written_story_ids.add(str(int(sid)))
                        total_written += 1

        # Pass 2: Extract remaining RedirectedResources/storydata_*.unity3d bundles
        for sid, bpath in sorted(redirected_bundles.items()):
            if sid in written_story_ids or str(int(sid)) in written_story_ids:
                continue
            try:
                extracted = self._extract_redirected_story_bundle(bpath, sid)
                if not extracted:
                    continue
                group_folder, sub_folder = get_story_hierarchy(sid)
                out_file = stories_out_dir / group_folder / sub_folder / f"storytimeline_{sid}.json"
                out_file.parent.mkdir(parents=True, exist_ok=True)
                with open(out_file, "w", encoding="utf-8") as fp:
                    json.dump(extracted, fp, ensure_ascii=False, indent=2)
                written_story_ids.add(sid)
                written_story_ids.add(str(int(sid)))
                total_written += 1
            except Exception as exc:
                logger.debug(f"Failed to extract story bundle {bpath.name}: {exc}")

        logger.info(f"Story Matcher: wrote {total_written} native storytimeline_<id>.json files -> {stories_out_dir}")
        return total_written

    # -----------------------------------------------------------------------
    # 4. Movie Subtitles (Automated Cygames CDN -> translations/movies/)
    # -----------------------------------------------------------------------
    def fetch_cdn_movie_bundles(self) -> List[Tuple[int, Path]]:
        cache_dir = self.dumps_dir.parent / ".cache" / "cdn_movies"
        cache_dir.mkdir(parents=True, exist_ok=True)
        manifest_cache = cache_dir.parent / "storydata2_assetmanifest"

        lines: List[str] = []
        if manifest_cache.is_file() and (time.time() - manifest_cache.stat().st_mtime < 86400 * 7):
            try:
                lines = manifest_cache.read_text(encoding="utf-8").splitlines()
            except Exception:
                pass

        if not lines:
            try:
                ver_req = urllib.request.Request(
                    "https://redive.estertion.win/last_version_jp.json",
                    headers={"User-Agent": "curl/7.81.0"},
                )
                with urllib.request.urlopen(ver_req, timeout=10) as resp:
                    vdata = json.loads(resp.read().decode())
                truth_ver = vdata.get("TruthVersion", "10071510")
            except Exception:
                truth_ver = "10071510"

            manifest_url = f"http://prd-priconne-redive.akamaized.net/dl/Resources/{truth_ver}/Jpn/AssetBundles/Windows/manifest/storydata2_assetmanifest"
            try:
                m_req = urllib.request.Request(manifest_url, headers={"User-Agent": "curl/7.81.0"})
                with urllib.request.urlopen(m_req, timeout=15) as resp:
                    m_bytes = resp.read()
                manifest_cache.write_bytes(m_bytes)
                lines = m_bytes.decode("utf-8").splitlines()
            except Exception as exc:
                logger.warning(f"Failed to fetch storydata2_assetmanifest from CDN: {exc}")

        movie_entries = [l for l in lines if "storydata_movie_" in l]
        logger.info(f"Cygames CDN: found {len(movie_entries)} cutscene bundles in manifest.")

        def download_bundle_worker(line: str) -> Optional[Tuple[int, Path]]:
            parts = line.split(",")
            path_part = parts[0]
            fn = Path(path_part).name
            stem = fn[:-len(".unity3d")]
            mid_str = stem[len("storydata_movie_") :]
            if not mid_str.isdigit():
                return None
            mid = int(mid_str)
            target = cache_dir / fn
            expected_size = int(parts[4]) if len(parts) > 4 and parts[4].isdigit() else 0
            if target.is_file() and target.stat().st_size == expected_size and expected_size > 0:
                return mid, target

            cdn_hash = parts[2]
            url = f"http://prd-priconne-redive.akamaized.net/dl/pool/AssetBundles/{cdn_hash[:2]}/{cdn_hash}"
            for attempt in range(4):
                try:
                    r = urllib.request.Request(url, headers={"User-Agent": "curl/7.81.0"})
                    with urllib.request.urlopen(r, timeout=12) as resp:
                        data = resp.read()
                    target.write_bytes(data)
                    return mid, target
                except Exception as e:
                    if attempt == 3:
                        logger.warning(f"Failed to download bundle {fn}: {e}")
                        return None
                    time.sleep(0.5 * (attempt + 1))
            return None

        results: List[Tuple[int, Path]] = []
        with ThreadPoolExecutor(max_workers=6) as pool:
            for item in pool.map(download_bundle_worker, movie_entries):
                if item is not None:
                    results.append(item)

        results.sort(key=lambda x: x[0])
        logger.info(f"Cygames CDN: verified/cached {len(results)} movie bundles in {cache_dir}")
        return results

    def build_movies(self) -> int:
        movies_out_dir = self.translations_out / "movies"
        movies_out_dir.mkdir(parents=True, exist_ok=True)

        # 1. Collect all translated movie bundles from Re:TL RedirectedResources
        redir_map: Dict[int, Path] = {}
        if self.redirected_dir and self.redirected_dir.is_dir():
            for fn in sorted(os.listdir(self.redirected_dir)):
                if fn.startswith("storydata_movie_") and fn.endswith(".unity3d"):
                    mid_str = fn[len("storydata_movie_") : -len(".unity3d")]
                    if mid_str.isdigit():
                        redir_map[int(mid_str)] = self.redirected_dir / fn

        # 2. Collect all CDN movie bundles from Cygames CDN
        cdn_bundles = self.fetch_cdn_movie_bundles()
        cdn_map: Dict[int, Path] = {mid: p for mid, p in cdn_bundles}

        # 3. Pre-extract pairs from RedirectedResources and pair with CDN Japanese cues to enrich story_map
        for mid, rpath in sorted(redir_map.items()):
            cdn_path = cdn_map.get(mid)
            if not cdn_path or not cdn_path.is_file():
                continue
            try:
                sf_en = unpack_unityfs_primary_node(rpath)
                cues_en = extract_movie_subtitles_from_serialized(sf_en, str(mid))
                sf_jp = unpack_unityfs_primary_node(cdn_path)
                cues_jp = extract_movie_subtitles_from_serialized(sf_jp, str(mid))
                for c_jp, c_en in zip(cues_jp, cues_en):
                    jpt = c_jp.get("text", "").strip()
                    ent = c_en.get("text", "").strip()
                    if jpt and ent and not has_unexpanded_backreferences(ent):
                        self._register_pair(self.story_map, jpt, ent)
                        if "\n" in jpt:
                            self._register_pair(self.story_map, jpt.replace("\n", ""), ent.replace("\n", " "))
            except Exception as e:
                logger.debug(f"Failed to cross-register pairs for movie {mid}: {e}")

        all_movie_ids = sorted(set(cdn_map.keys()) | set(redir_map.keys()))
        extracted_count = 0
        total_cues = 0
        punct_exclamations = re.compile(r"^[\s…\.\?!！？―ー~～・★☆ハート♡\n─—–−、,]+$")
        sound_gasp_re = re.compile(r"^[\s─—–−―ー…\.\?!！？\n]*[っッ]+[\s─—–−―ー…\.\?!！？\n]*$")

        for movie_id in all_movie_ids:
            movie_id_str = str(movie_id)
            try:
                # If authentic translated bundle exists in RedirectedResources, use it directly!
                use_cdn_logic = (movie_id not in redir_map)
                if movie_id in redir_map:
                    bundle_path = redir_map[movie_id]
                    sf = unpack_unityfs_primary_node(bundle_path)
                    cues = extract_movie_subtitles_from_serialized(sf, movie_id_str)
                    if cues and all(not c.get("text", "").strip() for c in cues) and movie_id in cdn_map:
                        bundle_path = cdn_map[movie_id]
                        sf = unpack_unityfs_primary_node(bundle_path)
                        cues = extract_movie_subtitles_from_serialized(sf, movie_id_str)
                        use_cdn_logic = True
                    elif cues:
                        valid_cues = []
                        for c in cues:
                            txt = c.get("text", "").strip()
                            if not txt:
                                continue
                            c["index"] = len(valid_cues)
                            c["text"] = txt
                            valid_cues.append(c)

                if use_cdn_logic:
                    bundle_path = cdn_map[movie_id]
                    sf = unpack_unityfs_primary_node(bundle_path)
                    cues = extract_movie_subtitles_from_serialized(sf, movie_id_str)
                    if not cues:
                        continue

                    valid_cues = []
                    for c in cues:
                        jp_text = c.get("text", "").strip()
                        cue_idx = c.get("index", len(valid_cues))
                        c["index"] = cue_idx

                        # 1. Custom / imported override
                        custom_key = f"{movie_id}_{cue_idx}"
                        custom_tr = self.custom_translations.get("movies", {}).get(custom_key)
                        if custom_tr and str(custom_tr).strip():
                            c["text"] = str(custom_tr).strip()
                            valid_cues.append(c)
                            continue

                        # 2. Re:TL story or UI mapping
                        en_text = self.story_map.get(jp_text) or self.ui_map.get(jp_text)
                        if not en_text and "\n" in jp_text:
                            flat_jp = jp_text.replace("\n", "")
                            en_text = self.story_map.get(flat_jp) or self.ui_map.get(flat_jp)
                        if not en_text:
                            en_text = self.translate_string(jp_text, primary_map=self.story_map, allow_regex=True)
                        if not en_text:
                            en_text = translate_story_heading(jp_text, extra_map=self.story_map)

                        if en_text and en_text.strip() and en_text != jp_text and not has_unexpanded_backreferences(en_text):
                            c["text"] = en_text.strip()
                        elif jp_text.startswith("♪") or "♪" in jp_text:
                            # Singing / humming - preserve musical notes
                            c["text"] = jp_text
                        elif punct_exclamations.match(jp_text):
                            # Pure punctuation, sound cues, or exclamations
                            norm = (
                                jp_text.replace("！？", "!?")
                                .replace("？！", "?!")
                                .replace("！", "!")
                                .replace("？", "?")
                                .replace("……", "...")
                                .replace("…", "...")
                                .replace("――", "--")
                                .replace("──", "--")
                                .replace("―", "-")
                                .replace("─", "-")
                                .replace("、", ", ")
                            )
                            c["text"] = norm
                        elif sound_gasp_re.match(jp_text):
                            # Gasp, sigh, or breathing sound cue
                            if "?" in jp_text or "？" in jp_text:
                                c["text"] = "...?"
                            elif "!" in jp_text or "！" in jp_text:
                                c["text"] = "...!"
                            else:
                                c["text"] = "..."
                        elif not has_kana_or_kanji(jp_text):
                            # Already Latin / English script or symbols without kana/kanji (e.g. 『──Enemy discovered』)
                            c["text"] = jp_text
                        elif jp_text:
                            # Untranslated Japanese cue -> record to missing translations
                            self.missing_translations["movies"][movie_id_str].append({
                                "index": cue_idx,
                                "start_time": c.get("start_time", 0.0),
                                "end_time": c.get("end_time", 0.0),
                                "jp": jp_text,
                                "en": "",
                            })
                            c["text"] = jp_text
                        else:
                            continue

                        valid_cues.append(c)

                if not valid_cues:
                    continue

                for c in valid_cues:
                    assert c.get("text", "").strip(), f"Empty cue found in {bundle_path.name}"
                    assert not has_unexpanded_backreferences(c["text"]), f"Unexpanded backreference in {bundle_path.name}: {c['text']}"
                    assert "Please! Hoo-chaaan!" not in c["text"], f"Dummy cue found in {bundle_path.name}"

                movie_payload = {
                    "movie_id": movie_id,
                    "subtitles": valid_cues,
                    "cues": valid_cues,
                }
                out_file = movies_out_dir / f"movie_{movie_id_str}.json"
                with open(out_file, "w", encoding="utf-8") as fp:
                    json.dump(movie_payload, fp, ensure_ascii=False, indent=2)

                extracted_count += 1
                total_cues += len(cues)
            except Exception as exc:
                logger.warning(f"Failed to extract movie bundle {bundle_path.name}: {exc}")

        # Comprehensive validation guards across all generated movie files
        all_movie_files = list(movies_out_dir.glob("movie_*.json"))
        assert len(all_movie_files) >= 400, f"Expected at least 400 movie files from CDN, got {len(all_movie_files)}"
        for mf in all_movie_files:
            with open(mf, "r", encoding="utf-8") as fp:
                mdata = json.load(fp)
            assert "movie_id" in mdata, f"Missing movie_id in {mf.name}"
            cues = mdata.get("cues", [])
            assert len(cues) > 0, f"No cues in {mf.name}"
            for c in cues:
                txt = c.get("text", "")
                assert txt and txt.strip(), f"Empty cue text in {mf.name}: {c}"
                assert not has_unexpanded_backreferences(txt), f"Unexpanded backreference in {mf.name}: {txt}"
                assert "Please! Hoo-chaaan!" not in txt, f"Dummy cue found in {mf.name}"
                phs = re.findall(r"\{(\d+|[a-zA-Z_]+)(?::[^}]*)?\}", txt)
                for ph in phs:
                    assert ph in ("0", "1", "2", "playername", "talentName"), f"Suspicious placeholder {{{ph}}} in {mf.name}: {txt}"

        logger.info(
            f"Movie Extractor: successfully extracted {extracted_count} movies ({total_cues} cues) -> {movies_out_dir}"
        )
        return extracted_count

    # -----------------------------------------------------------------------
    # 5. UI Paths (dumped_ui_paths.json + Static UI -> translations/ui_paths.json)
    # -----------------------------------------------------------------------
    def build_ui_path_translations(self, matched_const_jp: Set[str]) -> Tuple[int, int]:
        ui_paths_out: Dict[str, Dict[str, str]] = {}
        total_entries = 0

        # Match dumped_ui_paths.json if present
        dumped_ui_path = self.dumps_dir / "dumped_ui_paths.json"
        if dumped_ui_path.is_file():
            try:
                with open(dumped_ui_path, "r", encoding="utf-8") as fp:
                    dumped_ui: Dict[str, Dict[str, str]] = json.load(fp)
                for hpath, entries in dumped_ui.items():
                    if not isinstance(entries, dict):
                        continue
                    if "ProgressBarTitle" in hpath or "LabelPRogressPercent" in hpath:
                        continue
                    path_dict: Dict[str, str] = {}
                    for jp_text, existing_en in entries.items():
                        if "{0:F2}%" in jp_text or jp_text.startswith("Downloading") or jp_text.startswith("Starting Game"):
                            continue
                        if existing_en:
                            if not existing_en.strip() or has_unexpanded_backreferences(existing_en):
                                continue
                            if is_short_or_kana_row(jp_text):
                                continue
                            path_dict[jp_text] = existing_en
                            total_entries += 1
                            continue
                        if is_short_or_kana_row(jp_text):
                            continue
                        tr = self.translate_string(jp_text, primary_map=self.ui_map, allow_regex=True)
                        if not tr or tr == jp_text:
                            if has_kana_or_kanji(jp_text):
                                self.missing_translations["ui"][hpath].append({
                                    "jp": jp_text,
                                    "en": "",
                                })
                            continue
                        if not tr.strip() or has_unexpanded_backreferences(tr):
                            continue
                        if not validate_placeholder_parity(jp_text, tr):
                            continue
                        path_dict[jp_text] = tr
                        total_entries += 1
                    if path_dict:
                        ui_paths_out[hpath] = path_dict
            except Exception as exc:
                logger.warning(f"Failed to read dumped_ui_paths.json: {exc}")

        # Populate wildcard "*" bucket with static UI translations not already covered by ConstText
        wildcard_dict: Dict[str, str] = {}
        for jp_k, en_v in self.ui_map.items():
            if "\r" in jp_k:
                continue
            if jp_k in matched_const_jp and jp_k not in CAUTION_TEXTS:
                continue
            if is_short_or_kana_row(jp_k):
                continue
            if not en_v.strip() or has_unexpanded_backreferences(en_v):
                continue
            if not validate_placeholder_parity(jp_k, en_v):
                continue
            wildcard_dict[jp_k] = en_v

        # Ensure Main Story chapter prefixes are present in "*" for MainStoryTopTitleObject
        wildcard_dict["序章"] = "Prologue"
        wildcard_dict["終章"] = "Final Chapter"
        for ch in range(1, 16):
            wildcard_dict[f"第{ch}章"] = f"Chapter {ch}"
        for part, max_ch in ((2, 16), (3, 17), (4, 1)):
            for ch in range(1, max_ch + 1):
                wildcard_dict[f"第{part}部 第{ch}章"] = f"Part {part} Ch. {ch}"

        # Seed formatted Bond Rank & Connect labels (1..40)
        love_pt_path = "PartsDialogBulkLoveRankUpConfirm/LoveRankGroup/LovePointGroup/ObtainLovePt"
        merged_love_pt = dict(ui_paths_out.get(love_pt_path, {}))
        for rank_i in range(1, 41):
            jp_rank = f"絆ランク {rank_i}"
            en_rank = f"Bond Rank {rank_i}"
            wildcard_dict[jp_rank] = en_rank
            merged_love_pt[jp_rank] = en_rank
            wildcard_dict[f"コネクト {rank_i}"] = f"Connect {rank_i}"
        total_entries += len(merged_love_pt) - len(ui_paths_out.get(love_pt_path, {}))
        ui_paths_out[love_pt_path] = merged_love_pt

        if wildcard_dict:
            merged_wild = dict(ui_paths_out.get("*", {}))
            merged_wild.update(wildcard_dict)
            ui_paths_out["*"] = {k: merged_wild[k] for k in sorted(merged_wild.keys())}
            total_entries += len(ui_paths_out["*"])

        # Add scoped PartsHeader split drop-cap mappings (TitleLabel = first glyph, TitleLabel_2nd = remainder)
        header_first_char_map = {
            "イ": "E",
            "序": "P",
            "第": "P",
        }
        header_rest_map: Dict[str, str] = {
            "ベントストーリー": "vent Story",
            "章": "rologue",
        }
        for ch in range(1, 16):
            header_rest_map[f"{ch}章"] = f"art 1, Ch. {ch}"
        for part, max_ch in ((2, 16), (3, 17), (4, 1)):
            for ch in range(1, max_ch + 1):
                header_rest_map[f"{part}部 第{ch}章"] = f"art {part}, Ch. {ch}"

        for prefix_path in (
            "_Game/UI Root/ViewsArea/PartsHeader/SlideTop/WidgetOff/SlideLeft/PartsBackButton",
            "_Game/UI Root/ViewsArea/PartsHeader/SlideTop/WidgetOff/SlideLeft/PartsTitleOnly",
            "_Game/UI Root/ViewsArea/PartsHeader/SlideTop/SlideLeft/PartsBackButton",
            "_Game/UI Root/ViewsArea/PartsHeader/SlideTop/SlideLeft/PartsTitleOnly",
        ):
            p1 = f"{prefix_path}/TitleLabel"
            p2 = f"{prefix_path}/TitleLabel_2nd"
            merged_p1 = dict(ui_paths_out.get(p1, {}))
            merged_p1.update(header_first_char_map)
            total_entries += len(merged_p1) - len(ui_paths_out.get(p1, {}))
            ui_paths_out[p1] = merged_p1

            merged_p2 = dict(ui_paths_out.get(p2, {}))
            merged_p2.update(header_rest_map)
            total_entries += len(merged_p2) - len(ui_paths_out.get(p2, {}))
            ui_paths_out[p2] = merged_p2

        out_path = self.translations_out / "ui_paths.json"
        self.translations_out.mkdir(parents=True, exist_ok=True)
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(ui_paths_out, fp, ensure_ascii=False, indent=2)

        logger.info(
            f"UIPath Matcher: wrote {total_entries} entries across {len(ui_paths_out)} paths -> {out_path}"
        )
        return len(ui_paths_out), total_entries

    # -----------------------------------------------------------------------
    # 5. Text Settings & Version Manifest
    # -----------------------------------------------------------------------
    def build_text_settings(self) -> int:
        settings_out: Dict[str, Dict[str, object]] = {
            "global": {
                "font_size_scale": 1.0,
                "overflow": "",
            },
            "story_dialogue": {
                "font_size": 22,
                "spacing_y": 6,
            },
            "story_name": {
                "font_size": 24,
            },
        }
        for k in sorted(self.ui_settings.keys()):
            settings_out[k] = self.ui_settings[k]

        out_path = self.translations_out / "text_settings.json"
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(settings_out, fp, ensure_ascii=False, indent=2)

        logger.info(f"TextSettings Builder: wrote {len(settings_out)} rules -> {out_path}")
        return len(settings_out)

    def write_version_manifest(self, counts: Dict[str, int]) -> Path:
        today_str = datetime.datetime.now(datetime.timezone.utc).strftime("%Y.%m.%d")
        patch_ver = f"{today_str}-{self.retl_commit}"
        manifest = {
            "patch_version": patch_ver,
            "retl_commit": self.retl_commit,
            "generated_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "counts": counts,
        }
        out_path = self.translations_out / "version.json"
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(manifest, fp, ensure_ascii=False, indent=2)

        logger.info(f"Wrote version manifest ({patch_ver}) -> {out_path}")
        return out_path

    # -----------------------------------------------------------------------
    # Story Dialogue Dictionary (translations/story.json)
    # -----------------------------------------------------------------------
    def build_story_dict_translations(self) -> int:
        out_path = self.translations_out / "story.json"
        self.translations_out.mkdir(parents=True, exist_ok=True)
        valid_story = {k: v for k, v in self.story_map.items() if v and v.strip()}
        assert len(valid_story) > 300000, f"Expected >300,000 story entries, got {len(valid_story)}"
        assert not any(has_unexpanded_backreferences(v) for v in valid_story.values()), "Unexpanded backreferences found in story.json"
        assert not any("giovanni" in k.lower() for k in valid_story), "Dumper name Giovanni found in story.json keys"
        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(valid_story, fp, ensure_ascii=False, indent=2)
        logger.info(f"Story Dict Matcher: exported {len(valid_story)} entries -> {out_path}")
        return len(valid_story)

    def sync_translations(self, dest_dir: Path) -> None:
        dest_dir.mkdir(parents=True, exist_ok=True)
        logger.info(f"Syncing translations to {dest_dir}...")
        # Replace generated directory trees cleanly so stale/duplicate timelines do not persist
        for managed_sub in ("stories", "movies"):
            src_sub = self.translations_out / managed_sub
            dst_sub = dest_dir / managed_sub
            if dst_sub.is_dir():
                shutil.rmtree(dst_sub)

        for item in self.translations_out.iterdir():
            target = dest_dir / item.name
            if item.is_dir():
                shutil.copytree(item, target, dirs_exist_ok=True)
            else:
                shutil.copy2(item, target)

        # Feature 17: Purge corrupted Cesario artwork from destination textures
        dest_textures = dest_dir / "textures"
        if dest_textures.is_dir():
            for root, dirs, files in os.walk(dest_textures):
                for f in files:
                    if "bg_tex_01_chara3" in f:
                        try:
                            os.remove(os.path.join(root, f))
                            logger.info(f"Purged corrupted Cesario file: {os.path.join(root, f)}")
                        except Exception:
                            pass
                for d in dirs:
                    if "bg_tex_01_chara3" in d:
                        try:
                            shutil.rmtree(os.path.join(root, d))
                            logger.info(f"Purged corrupted Cesario dir: {os.path.join(root, d)}")
                        except Exception:
                            pass

        # Verify sync integrity
        synced_movies = dest_dir / "movies"
        assert (synced_movies / "movie_220900701.json").is_file(), "movie_220900701.json was not synced!"
        assert (synced_movies / "movie_211200801.json").is_file(), "movie_211200801.json was not synced!"
        m2209 = json.loads((synced_movies / "movie_220900701.json").read_text(encoding="utf-8"))
        for cue in m2209.get("cues", []):
            assert "Please! Hoo-chaaan!" not in cue.get("text", ""), "Dummy cue found in synced movie_220900701.json!"
        assert (dest_dir / "story.json").is_file(), "story.json was not synced!"
        logger.info(f"Successfully synced all translation assets to {dest_dir}")

    def load_custom_or_missing_overrides(self) -> int:
        """
        Loads user-provided or translator-edited translations from:
        1. translations/custom_translations.json
        2. translations/missing_translations.json (if 'en' fields are populated)
        """
        total_loaded = 0
        candidates = [
            self.reports_out / "custom_translations.json",
            self.reports_out / "missing_translations.json",
            self.translations_out / "custom_translations.json",
            self.translations_out / "missing_translations.json",
        ]
        for cpath in candidates:
            if cpath.is_file():
                counts = self.import_missing_translations(cpath)
                total_loaded += sum(counts.values())
        if total_loaded > 0:
            logger.info(f"Loaded {total_loaded} custom translation overrides.")
        return total_loaded

    def import_missing_translations(self, import_file: Path) -> Dict[str, int]:
        """
        Validates and merges populated 'en' translations from an import JSON file into memory stores.
        """
        import_path = Path(import_file).resolve()
        if not import_path.is_file():
            logger.warning(f"Translation import file not found: {import_path}")
            return {"total": 0}

        try:
            with open(import_path, "r", encoding="utf-8") as fp:
                data = json.load(fp)
        except Exception as exc:
            logger.error(f"Failed to parse translation import file {import_path}: {exc}")
            return {"total": 0}

        counts = {"movies": 0, "stories": 0, "synopses": 0, "const_text": 0, "master": 0, "ui": 0}

        # 1. Movies: { "movie_id": [ { "index": 0, "jp": "...", "en": "..." } ] }
        for mid_str, cue_list in data.get("movies", {}).items():
            if not isinstance(cue_list, list):
                continue
            for c in cue_list:
                if not isinstance(c, dict):
                    continue
                en = c.get("en", "").strip()
                jp = c.get("jp", "").strip()
                idx = c.get("index", 0)
                if en and not has_unexpanded_backreferences(en) and validate_placeholder_parity(jp, en):
                    self.custom_translations["movies"][f"{mid_str}_{idx}"] = en
                    if jp:
                        self.story_map[jp] = en
                    counts["movies"] += 1

        # 2. Stories: { "story_id": [ { "index": 0, "jp": "...", "en": "..." } ] }
        for sid_str, blk_list in data.get("stories", {}).items():
            if not isinstance(blk_list, list):
                continue
            for b in blk_list:
                if not isinstance(b, dict):
                    continue
                en = b.get("en", "").strip()
                jp = b.get("jp", "").strip()
                idx = b.get("index", 0)
                if en and not has_unexpanded_backreferences(en) and validate_placeholder_parity(jp, en):
                    self.custom_translations["stories"][f"{sid_str}_{idx}"] = en
                    if jp:
                        self.story_map[jp] = en
                    counts["stories"] += 1

        # 3. Synopses: { "story_id_or_key": { "jp": "...", "en": "..." } }
        for syn_key, sdata in data.get("synopses", {}).items():
            if isinstance(sdata, dict):
                en = sdata.get("en", "").strip()
                jp = sdata.get("jp", "").strip()
                sid = str(sdata.get("story_id", syn_key))
                col = str(sdata.get("col", ""))
            elif isinstance(sdata, str):
                en = sdata.strip()
                jp = ""
                sid = str(syn_key)
                col = ""
            else:
                continue
            if en and not has_unexpanded_backreferences(en):
                if jp and validate_placeholder_parity(jp, en):
                    self.story_map[jp] = en
                self.custom_translations["synopses"][str(syn_key)] = en
                if col:
                    self.custom_translations["synopses"][f"{sid}_{col}"] = en
                self.custom_translations["synopses"][str(sid)] = en
                counts["synopses"] += 1

        # 4. ConstText: { "text_id": { "jp": "...", "en": "..." } or "text" }
        for tid, cdata in data.get("const_text", {}).items():
            if isinstance(cdata, dict):
                en = cdata.get("en", "").strip()
                jp = cdata.get("jp", "").strip()
            elif isinstance(cdata, str):
                en = cdata.strip()
                jp = ""
            else:
                continue
            if en and not has_unexpanded_backreferences(en):
                self.custom_translations["const_text"][str(tid)] = en
                if jp:
                    self.ui_map[jp] = en
                counts["const_text"] += 1

        # 5. Master: { "table_name": [ { "id": "...", "col": 1, "jp": "...", "en": "..." } ] }
        for tbl, row_list in data.get("master", {}).items():
            if not isinstance(row_list, list):
                continue
            for r in row_list:
                if not isinstance(r, dict):
                    continue
                en = r.get("en", "").strip()
                jp = r.get("jp", "").strip()
                rid = str(r.get("id", ""))
                col = str(r.get("col", ""))
                if en and not has_unexpanded_backreferences(en):
                    self.custom_translations["master"][f"{tbl}_{rid}_{col}"] = en
                    if jp and validate_placeholder_parity(jp, en):
                        self.master_map[jp] = en
                    counts["master"] += 1

        # 6. UI: { "path": [ { "jp": "...", "en": "..." } ] }
        for hpath, uentries in data.get("ui", {}).items():
            if isinstance(uentries, list):
                for u in uentries:
                    if not isinstance(u, dict):
                        continue
                    en = u.get("en", "").strip()
                    jp = u.get("jp", "").strip()
                    if en and not has_unexpanded_backreferences(en) and validate_placeholder_parity(jp, en):
                        self.custom_translations["ui"][f"{hpath}_{jp}"] = en
                        if jp:
                            self.ui_map[jp] = en
                        counts["ui"] += 1

        total = sum(counts.values())
        if total > 0:
            logger.info(f"Imported and validated {total} translations from {import_path.name}: {counts}")
        return counts

    def write_missing_translations_report(self) -> Path:
        self.reports_out.mkdir(parents=True, exist_ok=True)
        out_path = self.reports_out / "missing_translations.json"

        cleaned_movies = {}
        for mid, cues in self.missing_translations["movies"].items():
            rem_cues = []
            for c in cues:
                ckey = f"{mid}_{c['index']}"
                if ckey not in self.custom_translations.get("movies", {}) and c["jp"] not in self.story_map:
                    rem_cues.append(c)
            if rem_cues:
                cleaned_movies[mid] = rem_cues

        cleaned_synopses = {}
        for sid, sdata in self.missing_translations["synopses"].items():
            if sid not in self.custom_translations.get("synopses", {}) and sdata.get("jp") not in self.story_map:
                cleaned_synopses[sid] = sdata

        cleaned_const = {}
        for tid, cdata in self.missing_translations["const_text"].items():
            if tid not in self.custom_translations.get("const_text", {}) and cdata.get("jp") not in self.ui_map:
                cleaned_const[tid] = cdata

        cleaned_master = {}
        cleaned_stories = {}
        for sid, blks in self.missing_translations["stories"].items():
            rem_blks = []
            for b in blks:
                bkey = f"{sid}_{b['index']}"
                if bkey not in self.custom_translations.get("stories", {}) and b["jp"] not in self.story_map:
                    rem_blks.append(b)
            if rem_blks:
                cleaned_stories[sid] = rem_blks

        cleaned_synopses = {}
        for sid, sdata in self.missing_translations["synopses"].items():
            if sid not in self.custom_translations.get("synopses", {}) and sdata.get("jp") not in self.story_map:
                cleaned_synopses[sid] = sdata

        cleaned_const = {}
        for tid, cdata in self.missing_translations["const_text"].items():
            if tid not in self.custom_translations.get("const_text", {}) and cdata.get("jp") not in self.ui_map:
                cleaned_const[tid] = cdata

        cleaned_master = {}
        for tbl, rows in self.missing_translations["master"].items():
            rem_rows = []
            for r in rows:
                mkey = f"{tbl}_{r.get('id')}_{r.get('col')}"
                if mkey not in self.custom_translations.get("master", {}) and r.get("jp") not in self.master_map:
                    rem_rows.append(r)
            if rem_rows:
                cleaned_master[tbl] = rem_rows

        cleaned_ui = {}
        for path, ulist in self.missing_translations["ui"].items():
            rem_ui = []
            for u in ulist:
                ukey = f"{path}_{u.get('jp')}"
                if ukey not in self.custom_translations.get("ui", {}) and u.get("jp") not in self.ui_map:
                    rem_ui.append(u)
            if rem_ui:
                cleaned_ui[path] = rem_ui

        total_movie_cues = sum(len(c) for c in cleaned_movies.values())
        total_story_blks = sum(len(b) for b in cleaned_stories.values())
        report = {
            "_header": {
                "title": "DaringTact Formatted Missing Translations Manifest",
                "instructions": (
                    "This file contains Japanese strings from Cygames servers and MasterDB that do not yet have an English translation. "
                    "Fill in the 'en' fields with valid English translations. "
                    "Then run 'python3 main.py --build-translations' (or choose menu option) to validate and merge them into the active translation assets."
                ),
                "generated_at": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                "summary": {
                    "movies_with_missing_cues": len(cleaned_movies),
                    "total_missing_movie_cues": total_movie_cues,
                    "stories_with_missing_dialogue": len(cleaned_stories),
                    "total_missing_story_dialogue": total_story_blks,
                    "missing_synopses": len(cleaned_synopses),
                    "missing_const_text": len(cleaned_const),
                    "master_tables_with_missing": len(cleaned_master),
                    "ui_paths_with_missing": len(cleaned_ui),
                },
            },
            "movies": cleaned_movies,
            "stories": cleaned_stories,
            "synopses": cleaned_synopses,
            "const_text": cleaned_const,
            "master": cleaned_master,
            "ui": cleaned_ui,
        }

        with open(out_path, "w", encoding="utf-8") as fp:
            json.dump(report, fp, ensure_ascii=False, indent=2)

        # Generate human-readable missing translations report grouped strictly by Category -> File/ID -> Missing items
        cat_report_path = self.reports_out / "missing_translations_by_category.txt"
        with open(cat_report_path, "w", encoding="utf-8") as fp:
            fp.write("================================================================================\n")
            fp.write(" DARINGTACT MISSING TRANSLATIONS (BY CATEGORY)\n")
            fp.write("================================================================================\n")
            fp.write("This file groups all Japanese strings needing English translation by category.\n\n")

            # 1. CUTSCENES / MOVIES
            fp.write("--------------------------------------------------------------------------------\n")
            fp.write(f"[CATEGORY: CUTSCENES / MOVIES] ({len(cleaned_movies)} movies, {total_movie_cues} cues)\n")
            fp.write("--------------------------------------------------------------------------------\n")
            if not cleaned_movies:
                fp.write("  None (All cutscenes translated!)\n\n")
            else:
                for mid, cues in sorted(cleaned_movies.items(), key=lambda x: int(x[0]) if x[0].isdigit() else 0):
                    fp.write(f"\n[Movie {mid}] ({len(cues)} missing cues)\n")
                    for c_idx, c in enumerate(cues, 1):
                        st = c.get('start_time', 0.0)
                        et = c.get('end_time', 0.0)
                        jp = c.get('jp', '').replace('\n', '\\n')
                        fp.write(f"  Missing {c_idx}: Cue #{c.get('index', 0)} [{st:.2f}s - {et:.2f}s]\n")
                        fp.write(f"    JP: {jp}\n")

            # 2. STORY TIMELINES
            fp.write("\n--------------------------------------------------------------------------------\n")
            fp.write(f"[CATEGORY: STORY TIMELINES] ({len(cleaned_stories)} stories, {total_story_blks} dialogue lines)\n")
            fp.write("--------------------------------------------------------------------------------\n")
            if not cleaned_stories:
                fp.write("  None (All story dialogue lines translated!)\n\n")
            else:
                for sid, blks in sorted(cleaned_stories.items(), key=lambda x: int(x[0]) if x[0].isdigit() else 0):
                    fp.write(f"\n[Story {sid}] ({len(blks)} missing dialogue lines)\n")
                    for b_idx, b in enumerate(blks, 1):
                        spk = b.get('speaker', '')
                        jp = b.get('jp', '').replace('\n', '\\n')
                        spk_str = f" (Speaker: {spk})" if spk else ""
                        fp.write(f"  Missing {b_idx}: Block #{b.get('index', 0)}{spk_str}\n")
                        fp.write(f"    JP: {jp}\n")

            # 3. EPISODE SYNOPSES & TITLES
            fp.write("\n--------------------------------------------------------------------------------\n")
            fp.write(f"[CATEGORY: EPISODE SYNOPSES & TITLES (story_detail)] ({len(cleaned_synopses)} entries)\n")
            fp.write("--------------------------------------------------------------------------------\n")
            if not cleaned_synopses:
                fp.write("  None (All episode titles and synopses translated!)\n\n")
            else:
                grouped_syn: Dict[str, List[Dict[str, object]]] = defaultdict(list)
                for skey, sdata in cleaned_synopses.items():
                    grouped_syn[str(sdata.get('story_id', skey))].append(sdata)

                for sid, sitems in sorted(grouped_syn.items(), key=lambda x: int(x[0]) if x[0].isdigit() else 0):
                    fp.write(f"\n[Story Episode {sid}]\n")
                    for idx, item in enumerate(sitems, 1):
                        col = item.get('col', 0)
                        col_name = "Title" if col == 2 else "Synopsis" if col == 3 else f"Col {col}"
                        jp = item.get('jp', '').replace('\n', '\\n')
                        fp.write(f"  Missing {idx}: Column {col} ({col_name})\n")
                        fp.write(f"    JP: {jp}\n")

            # 4. UI PATHS
            total_ui_items = sum(len(u) for u in cleaned_ui.values())
            fp.write("\n--------------------------------------------------------------------------------\n")
            fp.write(f"[CATEGORY: UI & SYSTEM PATHS] ({len(cleaned_ui)} paths, {total_ui_items} strings)\n")
            fp.write("--------------------------------------------------------------------------------\n")
            if not cleaned_ui:
                fp.write("  None (All UI paths translated!)\n\n")
            else:
                for path, ulist in sorted(cleaned_ui.items()):
                    fp.write(f"\n[UI Path: {path}] ({len(ulist)} strings)\n")
                    for u_idx, u in enumerate(ulist, 1):
                        jp = u.get('jp', '').replace('\n', '\\n')
                        fp.write(f"  Missing {u_idx}:\n")
                        fp.write(f"    JP: {jp}\n")

            # 5. CONST TEXT
            fp.write("\n--------------------------------------------------------------------------------\n")
            fp.write(f"[CATEGORY: CONST TEXT (SYSTEM LABELS)] ({len(cleaned_const)} strings)\n")
            fp.write("--------------------------------------------------------------------------------\n")
            if not cleaned_const:
                fp.write("  None (All ConstText strings translated!)\n\n")
            else:
                for tid, cdata in sorted(cleaned_const.items(), key=lambda x: int(x[0]) if x[0].isdigit() else 0):
                    jp = cdata.get('jp', '').replace('\n', '\\n')
                    fp.write(f"  Missing ID {tid}:\n")
                    fp.write(f"    JP: {jp}\n")

            # 6. MASTER DATABASE TABLES
            total_master_items = sum(len(r) for r in cleaned_master.values())
            fp.write("\n--------------------------------------------------------------------------------\n")
            fp.write(f"[CATEGORY: MASTER DATABASE TABLES] ({len(cleaned_master)} tables, {total_master_items} strings)\n")
            fp.write("--------------------------------------------------------------------------------\n")
            if not cleaned_master:
                fp.write("  None (All Master DB strings translated!)\n\n")
            else:
                for tbl, rows in sorted(cleaned_master.items()):
                    fp.write(f"\n[Table: {tbl}] ({len(rows)} strings)\n")
                    for r_idx, r in enumerate(rows, 1):
                        rid = r.get('id', '')
                        col = r.get('col', '')
                        jp = r.get('jp', '').replace('\n', '\\n')
                        fp.write(f"  Missing {r_idx}: Row {rid} (Column {col})\n")
                        fp.write(f"    JP: {jp}\n")

        txt_summary = self.reports_out / "missing_translations_summary.txt"
        with open(txt_summary, "w", encoding="utf-8") as fp:
            fp.write("========================================================\n")
            fp.write(" DaringTact Missing Translations Summary\n")
            fp.write("========================================================\n\n")
            fp.write(f"- Movies with missing cues: {len(cleaned_movies)}\n")
            fp.write(f"- Total missing movie cues: {total_movie_cues}\n")
            fp.write(f"  (Note: 125 Arc 1 & 2 movies are 100% translated from Re:TL bundles;\n")
            fp.write(f"   remaining missing cues are from newer Arc 3 / late event movies not translated by Re:TL)\n")
            fp.write(f"- Stories with missing dialogue lines: {len(cleaned_stories)}\n")
            fp.write(f"- Total missing story dialogue lines: {total_story_blks}\n")
            fp.write(f"- Story titles / episode sub-titles needing translation: {len(cleaned_synopses)}\n")
            fp.write(f"  (Note: 2,381 out of 3,038 episodes are translated in story_detail; remaining are newer episodes)\n")
            fp.write(f"- Missing ConstText strings: {len(cleaned_const)}\n")
            fp.write(f"  (Note: 5,720 strings translated; ~3,900 newer/untranslated in Re:TL)\n")
            fp.write(f"- Master DB tables with missing strings: {len(cleaned_master)}\n")
            fp.write(f"- UI paths with missing strings: {len(cleaned_ui)}\n\n")
            fp.write(f"Detailed category report written to: {cat_report_path}\n")
            fp.write(f"Detailed editable JSON written to: {out_path}\n")
            fp.write(f"To translate missing entries, edit reports/missing_translations.json and run:\n")
            fp.write(f"  python3 main.py --import-missing {out_path}\n")

        # Purge any residual report files in translations_out to keep runtime assets clean
        for stale_f in ("missing_translations.json", "missing_translations_by_category.txt", "missing_translations_summary.txt"):
            stale_path = self.translations_out / stale_f
            if stale_path.is_file():
                try:
                    stale_path.unlink()
                except Exception:
                    pass

        logger.info(
            f"Wrote missing translations manifest ({total_movie_cues} movie cues, {len(cleaned_synopses)} synopses) -> {out_path}"
        )
        return out_path

    def build_textures(self) -> Tuple[int, int]:
        """
        Extracts, cleans, and packages localized UIAtlases and Standalone textures
        from PriconneRe-TL into translations/textures/Atlas and translations/textures/Texture2D.
        Removes BepInEx hash suffixes (\\s*\\[[0-9A-Fa-f\\-]+\\]) so textures match Unity asset names directly.
        """
        atlas_out = self.translations_out / "textures" / "Atlas"
        tex2d_out = self.translations_out / "textures" / "Texture2D"
        atlas_out.mkdir(parents=True, exist_ok=True)
        tex2d_out.mkdir(parents=True, exist_ok=True)

        copied_atlases = 0
        copied_tex2d = 0

        # 1. Atlases
        src_atlases = self.retl_dir / "src" / "BepInEx" / "Translation" / "en" / "Other" / "atlases"
        if not src_atlases.is_dir():
            src_atlases = self.retl_dir / "Other" / "atlases"

        if src_atlases.is_dir():
            for src_file in src_atlases.iterdir():
                if not src_file.is_file():
                    continue
                if "bg_tex_01_chara3" in src_file.name:
                    continue

                clean_stem = re.sub(r"\s*\[[0-9A-Fa-f\-]+\]", "", src_file.stem)
                clean_name = f"{clean_stem}{src_file.suffix}"
                dest_clean = atlas_out / clean_name
                try:
                    shutil.copy2(src_file, dest_clean)
                    copied_atlases += 1
                    if clean_name != src_file.name:
                        dest_orig = atlas_out / src_file.name
                        shutil.copy2(src_file, dest_orig)
                except Exception as e:
                    logger.warning(f"Failed to copy atlas {src_file.name}: {e}")

        # 2. Standalone Textures (Texture2D)
        src_tex = self.retl_dir / "src" / "BepInEx" / "Translation" / "en" / "Texture"
        if not src_tex.is_dir():
            src_tex = self.retl_dir / "Texture"

        if src_tex.is_dir():
            for root, dirs, files in os.walk(src_tex):
                dirs[:] = [d for d in dirs if "bg_tex_01_chara3" not in d]
                rel_root = Path(root).relative_to(src_tex)
                clean_parts = [p.replace("[Dump]", "Dump") for p in rel_root.parts]
                target_sub = tex2d_out.joinpath(*clean_parts) if clean_parts else tex2d_out

                for fname in files:
                    if "bg_tex_01_chara3" in fname:
                        continue
                    if not fname.lower().endswith((".png", ".jpg", ".jpeg")):
                        continue

                    src_f = Path(root) / fname
                    clean_stem = re.sub(r"\s*\[[0-9A-Fa-f\-]+\]", "", src_f.stem)
                    clean_name = f"{clean_stem}{src_f.suffix}"

                    target_sub.mkdir(parents=True, exist_ok=True)
                    dest_clean = target_sub / clean_name
                    try:
                        shutil.copy2(src_f, dest_clean)
                        copied_tex2d += 1
                        if clean_name != fname:
                            dest_orig = target_sub / fname
                            shutil.copy2(src_f, dest_orig)
                    except Exception as e:
                        logger.warning(f"Failed to copy texture {fname}: {e}")

        logger.info(
            f"Built textures: {copied_atlases} UIAtlas files, {copied_tex2d} Texture2D files -> {self.translations_out / 'textures'}"
        )
        return copied_atlases, copied_tex2d

    def push_to_distribution_repo(
        self,
        repo_url: str = "git@github.com:HachiFridge/DaringTact-tl.git",
        repo_dir: Optional[Path] = None,
        branch: str = "main",
    ) -> bool:
        """
        Synchronizes clean translation assets, textures, and manifests to the
        DaringTact-tl GitHub repository, commits the changes, and pushes to origin/main.
        """
        if repo_dir is None:
            repo_dir = self.dumps_dir.parent / ".cache" / "DaringTact-tl"
        repo_dir = Path(repo_dir).resolve()
        repo_dir.parent.mkdir(parents=True, exist_ok=True)

        if self.retl_commit == "unknown":
            src_ver = self.translations_out / "version.json"
            if src_ver.is_file():
                try:
                    with open(src_ver, "r", encoding="utf-8") as vfp:
                        self.retl_commit = json.load(vfp).get("retl_commit", "unknown")
                except Exception:
                    pass
            if self.retl_commit == "unknown" and (self.retl_dir / ".git").is_dir():
                try:
                    cres = subprocess.run(
                        ["git", "-C", str(self.retl_dir), "log", "-1", "--format=%h (%cd): %s", "--date=short"],
                        capture_output=True,
                        text=True,
                        check=False,
                    )
                    if cres.returncode == 0 and cres.stdout.strip():
                        self.retl_commit = cres.stdout.strip()
                except Exception:
                    pass

        logger.info(f"Preparing distribution repository at {repo_dir}...")

        # 1. Clone or update repository
        if not (repo_dir / ".git").is_dir():
            logger.info(f"Cloning {repo_url} into {repo_dir}...")
            clone_res = subprocess.run(
                ["git", "clone", repo_url, str(repo_dir)],
                capture_output=True,
                text=True,
                check=False,
            )
            if clone_res.returncode != 0:
                logger.error(f"Failed to clone distribution repository: {clone_res.stderr.strip()}")
                return False
        else:
            subprocess.run(["git", "-C", str(repo_dir), "fetch", "origin"], check=False, capture_output=True)
            subprocess.run(["git", "-C", str(repo_dir), "checkout", branch], check=False, capture_output=True)
            pull_res = subprocess.run(
                ["git", "-C", str(repo_dir), "pull", "--ff-only", "origin", branch],
                capture_output=True,
                text=True,
                check=False,
            )
            logger.info(f"Distribution repo pull status: {pull_res.stdout.strip() or 'OK'}")

        # 2. Write distribution .gitignore
        repo_gitignore = repo_dir / ".gitignore"
        with open(repo_gitignore, "w", encoding="utf-8") as fp:
            fp.write("# OS & Cache files\n")
            fp.write(".DS_Store\n")
            fp.write("Thumbs.db\n")
            fp.write("*.tmp\n")
            fp.write("*.log\n")
            fp.write(".cache/\n")
            fp.write("__pycache__/\n")
            fp.write("*~\n")

        # 3. Write distribution README.md
        repo_readme = repo_dir / "README.md"
        with open(repo_readme, "w", encoding="utf-8") as fp:
            fp.write("# DaringTact-tl\n\n")
            fp.write("Official English translation data and localized assets for **DaringTact** (Princess Connect! Re:Dive JP translation layer).\n\n")
            fp.write("The in-game DaringTact runtime pulls and updates active translation packs directly from this repository.\n\n")
            fp.write("## Repository Contents\n")
            fp.write("- `version.json`: Release manifest, build timestamp, and asset statistics.\n")
            fp.write("- `translations/`:\n")
            fp.write("  - `master.json`: Localized Master DB tables (character names, skill descriptions, quest titles, etc.).\n")
            fp.write("  - `const_text.json`: System constants and UI string mappings.\n")
            fp.write("  - `ui_paths.json`: Exact UI hierarchy transforms and text overrides.\n")
            fp.write("  - `text_settings.json`: Typography, text wrapping, and font scaling configurations.\n")
            fp.write("  - `story.json`: Story dialogue translation database.\n")
            fp.write("  - `stories/`: Pre-compiled story timeline asset JSONs.\n")
            fp.write("  - `movies/`: Pre-compiled anime cutscene and movie subtitle cues.\n")
            fp.write("  - `textures/`:\n")
            fp.write("    - `Atlas/`: Localized UIAtlases (clean PNGs and JSON UV manifests).\n")
            fp.write("    - `Texture2D/`: Localized standalone game graphics, banners, and icons.\n\n")
            fp.write("## Upstream Sources\n")
            fp.write(f"- Upstream Re:TL commit: `{self.retl_commit}`\n")
            fp.write("- Generated with [DaringTact-Tools](https://github.com/HachiFridge/DaringTact-Tools)\n")

        # 4. Copy version.json to root
        root_ver = repo_dir / "version.json"
        src_ver = self.translations_out / "version.json"
        if src_ver.is_file():
            shutil.copy2(src_ver, root_ver)

        # 5. Mirror clean translations/ into repo_dir/translations
        dest_trans = repo_dir / "translations"
        dest_trans.mkdir(parents=True, exist_ok=True)

        EXCLUDED_NAMES = {
            "missing_translations.json",
            "missing_translations_by_category.txt",
            "missing_translations_summary.txt",
            "custom_translations.json",
            ".DS_Store",
            "Thumbs.db",
        }

        for item in self.translations_out.iterdir():
            if item.name in EXCLUDED_NAMES:
                continue
            target = dest_trans / item.name
            if item.is_dir():
                shutil.copytree(item, target, dirs_exist_ok=True)
            else:
                shutil.copy2(item, target)

        # Clean any accidental report files in dest_trans
        for ex in EXCLUDED_NAMES:
            ex_p = dest_trans / ex
            if ex_p.is_file():
                try:
                    ex_p.unlink()
                except Exception:
                    pass

        # 6. Git stage, commit, and push
        logger.info("Staging distribution assets in DaringTact-tl...")
        subprocess.run(["git", "-C", str(repo_dir), "add", "-A"], check=True)

        status_res = subprocess.run(
            ["git", "-C", str(repo_dir), "status", "--porcelain"],
            capture_output=True,
            text=True,
            check=True,
        )

        if not status_res.stdout.strip():
            logger.info("Distribution repository is already up to date. Nothing to commit.")
            return True

        today_str = datetime.datetime.now(datetime.timezone.utc).strftime("%Y.%m.%d")
        commit_msg = f"Update translations & textures (Re:TL {self.retl_commit} - {today_str})"
        logger.info(f"Committing changes: {commit_msg}...")
        commit_res = subprocess.run(
            ["git", "-C", str(repo_dir), "commit", "-m", commit_msg],
            capture_output=True,
            text=True,
            check=False,
        )
        if commit_res.returncode != 0:
            logger.error(f"Git commit failed: {commit_res.stderr.strip()}")
            return False

        logger.info(f"Pushing translations to {repo_url} on branch {branch}...")
        push_res = subprocess.run(
            ["git", "-C", str(repo_dir), "push", "-u", "origin", branch],
            capture_output=True,
            text=True,
            check=False,
        )
        if push_res.returncode != 0:
            logger.error(f"Git push failed: {push_res.stderr.strip()}")
            return False

        logger.info(f"[+] Successfully pushed translations to {repo_url} (branch {branch})!")
        return True

    def build_all(self) -> Dict[str, int]:
        t0 = time.time()
        self.load_custom_or_missing_overrides()
        self.load_retl_sources()

        master_tables, master_entries, _ = self.build_master_translations()
        const_entries, matched_const_jp = self.build_const_text_translations()
        story_timelines = self.build_story_translations()
        story_dict_entries = self.build_story_dict_translations()
        movie_subtitles = self.build_movies()
        ui_paths, ui_entries = self.build_ui_path_translations(matched_const_jp)
        text_settings_count = self.build_text_settings()
        ui_atlases, textures_2d = self.build_textures()
        self.write_missing_translations_report()

        counts = {
            "master_tables": master_tables,
            "master_entries": master_entries,
            "const_text_entries": const_entries,
            "story_timelines": story_timelines,
            "story_entries": story_dict_entries,
            "movie_subtitles": movie_subtitles,
            "ui_paths": ui_paths,
            "ui_path_entries": ui_entries,
            "text_settings": text_settings_count,
            "ui_atlases": ui_atlases,
            "textures_2d": textures_2d,
            "missing_manifest": 1,
        }
        self.write_version_manifest(counts)
        elapsed = time.time() - t0
        logger.info(f"Completed native DaringTact translation build in {elapsed:.2f}s!")
        return counts


if __name__ == "__main__":
    import argparse
    import shutil

    default_sync = Path(__file__).resolve().parent.parent.parent.parent / "DaringTact" / "assets" / "translations"
    if not default_sync.is_dir() and Path("/home/kitfox/DaringTact/assets/translations").parent.is_dir():
        default_sync = Path("/home/kitfox/DaringTact/assets/translations")

    parser = argparse.ArgumentParser(description="PriconneRe-TL Offline Native Translation Matcher")
    parser.add_argument("--dumps-dir", type=str, default=None, help="Directory containing JP dumps (default: Dumps/)")
    parser.add_argument("--translations-out", type=str, default=None, help="Target output directory (default: translations/)")
    parser.add_argument("--retl-dir", type=str, default=None, help="Path to local PriconneRe-TL repo")
    parser.add_argument(
        "--sync-dest",
        type=str,
        default=str(default_sync),
        help=f"Optional target directory to sync built translations to (default: {default_sync})",
    )
    parser.add_argument("--no-sync", action="store_true", help="Do not sync generated translations")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(message)s")

    base_dir = Path(__file__).resolve().parent.parent
    dumps_path = Path(args.dumps_dir) if args.dumps_dir else (base_dir / "Dumps")
    out_path = Path(args.translations_out) if args.translations_out else (base_dir / "translations")
    retl_path = Path(args.retl_dir) if args.retl_dir else None

    matcher = ReTLMatcher(dumps_dir=dumps_path, translations_out=out_path, retl_dir=retl_path)
    counts = matcher.build_all()

    if not args.no_sync and args.sync_dest:
        dest_dir = Path(args.sync_dest)
        matcher.sync_translations(dest_dir)

