# Tahoe Speech: the speech engines of macOS Tahoe in one NVDA synthesizer.
import json, math, queue, re, threading, time, weakref
from collections import OrderedDict
import config, globalVars, nvwave, wx
from autoSettingsUtils.driverSetting import BooleanDriverSetting, DriverSetting, NumericDriverSetting
from logHandler import log
from speech.commands import BreakCommand, CharacterModeCommand, IndexCommand, LangChangeCommand, PitchCommand, RateCommand, VolumeCommand
from synthDriverHandler import SynthDriver as Base, VoiceInfo, synthDoneSpeaking, synthIndexReached
from . import _tahoeCore as core

MAX_ENGINES = 2  # the voice in use, and one more for text in another language


# VoiceOver's own scales, taken from its code. 50 is normal.
def rateFactor(percent):
	s = percent / 100
	return 0.125 + 1.75 * s if s < 0.5 else 1 + 6 * (s - 0.5)


def pitchFactor(percent):
	p = percent / 100
	return 0.5 + p if p < 0.5 else 2 * p


# iPhone VoiceOver speed for each percentage, checked against recordings of Apple's Eloquence
ELOQUENCE_SPEED = (
	6, 7, 8, 8, 9, 10, 11, 12, 13, 14,
	15, 15, 16, 17, 18, 19, 20, 21, 22, 22,
	23, 24, 25, 26, 27, 28, 29, 29, 30, 31,
	32, 33, 34, 35, 36, 36, 37, 38, 39, 40,
	41, 42, 42, 43, 44, 45, 46, 47, 48, 49,
	50, 52, 54, 57, 60, 62, 65, 67, 70, 72,
	75, 77, 80, 82, 85, 87, 90, 92, 95, 97,
	99, 102, 105, 107, 110, 112, 115, 117, 119, 122,
	125, 127, 130, 132, 135, 137, 140, 142, 145, 147,
	150, 152, 155, 157, 160, 162, 164, 167, 170, 172,
	175,
)
SAME = {"Reed": "Jacques", "Jacques": "Reed"}  # French (France) has Jacques in Reed's place
FIRST = {"eloquence": ("en-US", "Reed"), "vocalizer": ("en-US", "Samantha"), "macintalk": ("en-US", "Fred"), "siri": ("en-US", "nora.gryphon")}


class SavedSetting(NumericDriverSetting):
	"""Hidden: what was chosen for the voices that are not in use now. (NVDA expects a list box for a hidden text setting, but not for a number.)"""

	def _get_configSpec(self):
		return "string(default=None)"


def _number(id, label, default, low, high, step=5, large=10):
	return NumericDriverSetting(id, label, False, defaultVal=default, minVal=low, maxVal=high, normalStep=step, largeStep=large)


def _box(id, label, default):
	return BooleanDriverSetting(id, label, False, defaultVal=default)


EQUALIZER = (
	_number("eqUltraLow", _("E&qualizer, ultra-lows (decibels)"), 0, -20, 20, 1, 5),
	_number("eqLow", _("Equalizer, lows (decibels)"), 0, -20, 20, 1, 5),
	_number("eqMid", _("Equalizer, mids (decibels)"), 0, -20, 20, 1, 5),
	_number("eqHigh", _("Equalizer, highs (decibels)"), 0, -20, 20, 1, 5),
)
# As in the Eloquence add-on: NVDA's "voice" is the language here, and its "variant" is the voice.
_voice = Base.VoiceSetting()
SHARED = (
	DriverSetting("family", _("Speech &family"), True, defaultVal="eloquence", displayName=_("Speech family")),
	DriverSetting("voice", _("L&anguage"), True, displayName=_("Language")),
	DriverSetting("variant", _voice.displayNameWithAccelerator, True, displayName=_voice.displayName),
	Base.RateSetting(),
	Base.PitchSetting(),
)
OWN = {  # every setting VoiceOver offers for a voice of each family
	"eloquence": (
		Base.InflectionSetting(),
		Base.VolumeSetting(),
		_number("rateMultiplier", _("Rate m&ultiplier (percent)"), 100, 50, 200),
		_number("pitchBase", _("Pitch &base"), 65, 0, 100),
		_number("headSize", _("Hea&d size"), 50, 0, 100),
		_number("roughness", _("Rou&ghness"), 0, 0, 100),
		_number("breathiness", _("Breathi&ness"), 0, 0, 100),
		_box("higherSampleRate", _("&Higher sample rate"), True),
		_box("phrasePrediction", _("Phrase prediction"), False),
		_box("abbreviationDictionary", _("Abbreviation dictionary"), True),
		_box("communityDictionary", _("Community dictionary"), False),
	),
	"vocalizer": (
		Base.VolumeSetting(),
		_number("timbre", _("&Timbre (percent)"), 100, 50, 200),
		_number("sentencePause", _("Se&ntence pause"), 1, 0, 9, 1, 3),
	),
	"macintalk": (
		Base.VolumeSetting(),
		_number("pitchRange", _("Pitch ran&ge (percent)"), 100, 0, 200),
		_number("slowest", _("Words per minute, mi&nimum"), 50, 50, 175),
		_number("fastest", _("Words per minute, ma&ximum"), 500, 176, 900, 10, 50),
	),
	"siri": (Base.VolumeSetting(), DriverSetting("style", _("Speaking st&yle"), False, defaultVal="siri", displayName=_("Speaking style"))),
}
SAVED = SavedSetting("_saved", "saved", False, defaultVal=0)
LIMITS = {s.id: (s.minVal, s.maxVal) for x in (SHARED, EQUALIZER, *OWN.values()) for s in x if isinstance(s, NumericDriverSetting)}
DEFAULTS = {f: {s.id: s.defaultVal for s in (*SHARED[3:], *x, *EQUALIZER)} | {"rate": 50, "pitch": 50, "volume": 100} for f, x in OWN.items()}
CHOICES = ("family", "voice", "variant")


class SynthDriver(Base):
	name = "tahoeSpeech"
	description = "Tahoe Speech"
	supportedCommands = {IndexCommand, CharacterModeCommand, LangChangeCommand, BreakCommand, PitchCommand, RateCommand, VolumeCommand}
	supportedNotifications = {synthIndexReached, synthDoneSpeaking}

	@classmethod
	def check(cls):
		return core.available()

	def __init__(self):
		super().__init__()
		self._store = {}  # voice: its settings that differ from the usual ones
		self._last = {}  # family: language and voice used last; "family language": voice used last
		self._now = dict(DEFAULTS["eloquence"])
		self._family = self._lang = self._name = None
		self._switch = threading.RLock()  # a voice and its settings change together
		self._loading = True  # until NVDA has given the saved settings
		self._choose("eloquence")
		self._engines = []
		self._players = {}
		self._player = None
		self._gen = 0  # goes up at every cancel; older speech is dropped
		self._busy = self._sound = None
		self._jobs = queue.Queue()
		self._thread = threading.Thread(target=self._work, name="tahoeSpeech", daemon=True)
		self._thread.start()
		core.listeners.append(self._voicesChanged)

	def terminate(self):
		if self._voicesChanged in core.listeners:
			core.listeners.remove(self._voicesChanged)
		self.cancel()
		self._jobs.put(None)
		self._thread.join(3)
		for e in self._engines:
			e.close()
		for p in self._players.values():
			p.close()
		self._players = {}
		self._player = None

	# ---- choosing the family, language and voice
	def _key(self, family=None, name=None):
		return f"{family or self._family} {name or self._name}" + ("" if (family or self._family) == "eloquence" else f" {self._lang}")

	def _usual(self, key):
		"""A voice's settings before anything was changed."""
		family, name = key.split(" ")[:2]
		d = dict(DEFAULTS[family])
		if family == "eloquence":
			d["pitchBase"], _volume, d["inflection"], d["headSize"], d["roughness"], d["breathiness"] = core.PRESETS[name]
		return d

	def _remember(self):
		if self._name:
			key = self._key()
			usual = self._usual(key)
			self._store[key] = {k: v for k, v in self._now.items() if v != usual.get(k) or k in ("rate", "volume")}
			self._last[self._family] = f"{self._lang} {self._name}"
			self._last[f"{self._family} {self._lang}"] = self._name

	def _choose(self, family, lang=None, name=None):
		"""Moves to a voice and brings back its own settings. Without a language or name: the ones used last there."""
		have = core.voices()
		if family not in have or not have[family]:
			return
		with self._switch:
			self._move(have[family], family, lang, name)

	def _move(self, x, family, lang, name):
		self._remember()
		if not lang:
			lang, last = (self._last.get(family) or "- -").split(" ")
			if last not in x.get(lang, ()):
				lang = next((k for k in (self._lang, FIRST[family][0]) if k in x), sorted(x)[0])
			else:
				name = last
		names = x[lang]
		for n in (name, SAME.get(name), self._last.get(f"{family} {lang}"), self._name if family == self._family else None, SAME.get(self._name), FIRST[family][1], names[0]):
			if n in names:
				name = n
				break
		if (family, lang, name) == (self._family, self._lang, self._name):
			return
		self._family, self._lang, self._name = family, lang, name
		key = self._key()
		kept = self._store.get(key, {})
		self._now = {**self._usual(key), **{k: self._now[k] for k in ("rate", "volume")}, **{k: v for k, v in kept.items() if k in DEFAULTS[family]}}

	def _chosen(self, what):
		"""After the person chose something: load the voice, and bring NVDA's windows and settings ring up to date."""
		if self._loading:
			return
		self._warm()
		me = weakref.ref(self)
		wx.CallAfter(lambda: me() and _refresh(me(), what))

	def _get_supportedSettings(self):
		return (*SHARED, *OWN[self._family], *EQUALIZER, SAVED)

	def getConfigSpec(self):
		seen = {s.id: s for x in (SHARED, *OWN.values(), EQUALIZER, (SAVED,)) for s in x}
		return self._getConfigSpecForSettings(list(seen.values()))

	def initSettings(self):
		first = not config.conf["speech"].isSet(self.name)
		if first:
			self._fromOldAddon()
		super().initSettings()
		self._loading = False
		self._warm()

	def loadSettings(self, onlyChanged=False):
		before, self._loading = self._loading, True
		try:
			super().loadSettings(onlyChanged)
		finally:
			self._loading = before
		if not before:
			self._warm()

	def _fromOldAddon(self):
		"""Version 1 was four synthesizers. Their settings are carried over once."""
		for family in ("siri", "macintalk", "vocalizer", "eloquence"):
			old = "tahoe" + {"eloquence": "Eloquence", "vocalizer": "Vocalizer", "macintalk": "MacinTalk", "siri": "Siri"}[family]
			try:
				if not config.conf["speech"].isSet(old):
					continue
				c = config.conf["speech"][old].dict()
				if family == "eloquence":
					lang, name = c["voice"], c["variant"]
				else:
					name, lang = c["voice"].split(" ")
				if name not in core.voices().get(family, {}).get(lang, ()):
					continue
				self._choose(family, lang, name)
				for k, v in c.items():
					if k in LIMITS and k in DEFAULTS[family]:
						self._put(k, v)
			except Exception:
				log.debugWarning("Tahoe speech: old settings were not usable", exc_info=True)

	def _get_family(self):
		return self._family

	def _set_family(self, v):
		if v != self._family:
			self._choose(v)
			self._chosen("family")

	def _get_availableFamilys(self):
		have = core.voices()
		return OrderedDict((f, VoiceInfo(f, n)) for f, n in core.FAMILIES.items() if have.get(f))

	def _get_voice(self):
		return f"{self._family} {self._lang}"

	def _set_voice(self, v):
		family, _space, lang = str(v).partition(" ")
		if lang not in core.voices().get(family, ()):
			raise ValueError(v)
		if (family, lang) != (self._family, self._lang):
			self._choose(family, lang)
			self._chosen("voice")

	def _get_availableVoices(self):
		names = sorted(((core.languageName(x), x) for x in core.voices()[self._family]), key=lambda x: x[0].lower())
		return OrderedDict((f"{self._family} {x}", VoiceInfo(f"{self._family} {x}", n, x.replace("-", "_"))) for n, x in names)

	def _get_variant(self):
		return self._name

	def _set_variant(self, v):
		if v != self._name and v in core.voices()[self._family][self._lang]:
			self._choose(self._family, self._lang, v)
			self._chosen("variant")

	def _get_availableVariants(self):
		return OrderedDict((n, VoiceInfo(n, core.voiceName(n), self._lang.replace("-", "_"))) for n in core.voices()[self._family][self._lang])

	def _get_availableStyles(self):
		return OrderedDict((k, VoiceInfo(k, n)) for k, n in core.styles(self._loaderName(self._name, self._lang)) or [["siri", "Default"]])

	def _get_style(self):
		v = self._now.get("style", "siri")
		return v if v in self.availableStyles else "siri"

	def _set_style(self, v):
		self._now["style"] = str(v)

	def _put(self, id, v):
		self._now[id] = max(LIMITS[id][0], min(LIMITS[id][1], int(v)))

	def _get__saved(self):
		self._remember()
		# single quotes, because NVDA's configuration file cannot hold both kinds
		return json.dumps({"voices": self._store, "last": self._last}, separators=(",", ":")).replace('"', "'")

	def _set__saved(self, v):
		try:
			d = json.loads(str(v).replace("'", '"'))
			here = self._store.get(self._key())
			self._store, self._last = {k: dict(x) for k, x in d["voices"].items()}, {k: str(x) for k, x in d["last"].items()}
			if here:
				self._store[self._key()] = here
		except (ValueError, KeyError, TypeError, AttributeError):
			pass  # nothing saved yet

	def _voicesChanged(self):
		"""Voices were downloaded or removed. The running engines do not know about that, so new ones take over."""
		self._jobs.put(("renew", self._gen))
		x = core.voices()
		if self._name not in x.get(self._family, {}).get(self._lang, ()):
			f = self._family
			self._last.pop(f"{f} {self._lang}", None)
			if self._lang in x.get(f, {}):
				self._choose(f, self._lang)
			else:
				self._last.pop(f, None)
				self._choose(f if x.get(f) else "eloquence")
		self._chosen("voices")

	def letGo(self, voice):
		"""Called from another thread before a downloaded voice is removed: its files must not be in use."""
		done = threading.Event()
		if voice == self._loaderName(self._name, self._lang):
			self.cancel()
		self._jobs.put(("release", voice, done))
		done.wait(3)

	# ---- what the engines are told
	def _loaderName(self, name, lang):
		return f"{self._family} {name} {lang}"

	def _voiceFor(self, lang):
		"""The loader's name for the voice to use, given a language the text asks for (or None), and that voice's settings."""
		name, own = self._name, self._lang
		if lang:
			want = lang.replace("_", "-").lower()
			if want.split("-")[0] != own.split("-")[0].lower():
				x = core.voices()[self._family]
				c = sorted(k for k in x if k.split("-")[0].lower() == want.split("-")[0])
				if c:
					own = next((k for k in c if k.lower() == want), c[0])
					name = next((n for n in (name, SAME.get(name), self._last.get(f"{self._family} {own}")) if n in x[own]), x[own][0])
					key = f"{self._family} {name}" + ("" if self._family == "eloquence" else f" {own}")
					return self._loaderName(name, own), {**self._usual(key), **self._store.get(key, {})}
		return self._loaderName(name, own), self._now

	def _options(self, v, name, rate, pitch, volume):
		r, m = rateFactor(rate), pitchFactor(pitch)
		if self._family == "eloquence":
			b = v["pitchBase"]
			low = min(40, b)
			p = low + (b - low) * m if m < 1 else b + (m - 1) * (100 - b)
			o = (
				f"rate={ELOQUENCE_SPEED[rate]},pitch={int(p + 0.5)},volume={int(core.PRESETS[name.split(' ')[1]][1] * volume / 100 + 0.5)},"
				f"inflection={v['inflection']},head={v['headSize']},roughness={v['roughness']},breathiness={v['breathiness']},boost={v['rateMultiplier']},"
				f"hq={int(v['higherSampleRate'])},phrases={int(v['phrasePrediction'])},abbreviations={int(v['abbreviationDictionary'])},community={int(v['communityDictionary'])}"
			)
		elif self._family == "vocalizer":
			o = (
				f"rate={50 + 50 * r if r < 1 else 100 * r:.0f},pitch={50 + 50 * m if m < 1 else 100 * m:.0f},volume={0.8 * volume:.0f},"
				f"timbre={v['timbre']},pause={v['sentencePause']}"
			)
		elif self._family == "macintalk":
			low, high = v["slowest"], v["fastest"]
			o = f"rate={low + (175 - low) * r if r < 1 else 175 + (high - 175) * (r - 1):.0f},volume={volume / 100:.2f}"
			if pitch != 50:  # semitones up or down from the voice's own pitch
				o += f",pitch={12 * math.log2(m):+.2f}"
			if v["pitchRange"] != 100:
				o += f",range={v['pitchRange']}"
		else:
			o = f"rate={0.5 + 0.5 * r if r < 1 else r:.3f},pitch={0.5 + 0.5 * m if m < 1 else m:.3f},volume={0.008 * volume:.3f}"
			if v.get("style", "siri") != "siri":
				o += f",style={v['style'].replace(',', ';')}"
		for k, n in (("eqUltraLow", "ultralow"), ("eqLow", "low"), ("eqMid", "mid"), ("eqHigh", "high")):
			if v[k]:
				o += f",{n}={v[k]}"
		return o

	def _clean(self, text):
		text = re.sub(r"[\x00-\x20\x7f-\x9f\u2028\u2029]+", " ", text)
		if self._family == "eloquence":
			return text.replace("`", " ")  # a backquote starts a command in Eloquence
		if self._family == "macintalk":
			return text.replace("[[", "[ [")  # double brackets are commands to MacinTalk
		return text.replace("\\", " ")  # and backslashes to Vocalizer and Siri

	# ---- speaking
	def speak(self, speechSequence):
		items, text = [], []
		rate, pitch, volume, lang = self._now["rate"], self._now["pitch"], self._now["volume"], None

		def flush():
			t = self._clean("".join(text))
			text.clear()
			if t.strip():
				with self._switch:
					name, v = self._voiceFor(lang)
					items.append(("text", name, self._options(v, name, rate, pitch, volume), t.strip(), rate))

		for c in speechSequence:
			if isinstance(c, str):
				text.append(c)
				continue
			if isinstance(c, CharacterModeCommand):
				continue
			flush()
			if isinstance(c, IndexCommand):
				items.append(("index", c.index))
			elif isinstance(c, BreakCommand):
				items.append(("break", c.time))
			elif isinstance(c, LangChangeCommand):
				lang = c.lang
			elif isinstance(c, RateCommand):
				rate = max(0, min(100, int(c.newValue)))
			elif isinstance(c, PitchCommand):
				pitch = max(0, min(100, int(c.newValue)))
			elif isinstance(c, VolumeCommand):
				volume = max(0, min(100, int(c.newValue)))
		flush()
		self._jobs.put(("speak", self._gen, items))

	def cancel(self):
		self._gen += 1
		e, q = self._busy, self._sound
		if e:
			e.stop()
		if q:
			q.put(None)  # do not wait for the engine to notice
		p = self._player
		if p:
			p.stop()

	def pause(self, switch):
		p = self._player
		if p:
			p.pause(switch)

	def _engine(self, voice):
		"""The engine for a voice, as soon as it is free."""
		while True:
			self._engines = [e for e in self._engines if not e.dead]
			e = next((e for e in self._engines if e.voice == voice), None)
			if not e:
				while len(self._engines) >= MAX_ENGINES:
					old = min(self._engines, key=lambda e: e.used)
					self._engines.remove(old)
					threading.Thread(target=old.close, name="tahoeClose", daemon=True).start()
				e = core.Engine(voice)
				self._engines.append(e)
			if e.idle.wait(0.05):
				return e

	def _getPlayer(self, rate):
		p = self._players.get(rate)
		if not p:
			p = self._players[rate] = nvwave.WavePlayer(channels=1, samplesPerSec=rate, bitsPerSample=16, outputDevice=config.conf["audio"]["outputDevice"])
		self._player = p
		return p

	def _warm(self):
		self._jobs.put(("warm", self._gen))

	def _work(self):
		pictured = set()
		while True:
			try:
				job = self._jobs.get(timeout=4)
			except queue.Empty:  # nothing to say for a while: make sure the next start with this voice is a warm one
				voice = self._loaderName(self._name, self._lang)
				if not self._loading and voice not in pictured:
					pictured.add(voice)
					threading.Thread(target=core.makePicture, args=(voice,), name="tahoePicture", daemon=True).start()
				continue
			if not job:
				return
			try:
				if job[0] == "warm":
					if self._jobs.empty():
						self._doWarm()
				elif job[0] == "release":
					for e in [e for e in self._engines if e.voice == job[1]]:
						e.close()
						self._engines.remove(e)
					job[2].set()
				elif job[0] == "renew":
					pictured.clear()
					for e in self._engines:
						e.close()
					self._engines = []
				elif job[1] == self._gen:
					self._speakJob(job[1], job[2])
			except Exception:
				log.error("Tahoe speech failed", exc_info=True)
				if job[0] == "speak" and job[1] == self._gen:
					synthDoneSpeaking.notify(synth=self)

	def _doWarm(self):
		"""Loads the current voice, silently, while there is nothing to say."""
		with self._switch:
			voice, v = self._voiceFor(None)
			options = self._options(v, voice, 50, 50, 100)
		for _attempt in range(2):  # an unusable warm start removes itself, and then the second try works
			e = self._engine(voice)
			e.ready.wait(10)
			if e.warm:
				return
			if e.dead:
				continue
			try:
				q = e.start(options, "a")
			except OSError:
				continue
			while c := q.get():
				if c is core.DIED:
					break
			if not c:
				return

	def _speakJob(self, gen, items):
		pend, pendRate = b"", self._player.samplesPerSec if self._player else 22050  # sound held until it is known whether an index follows

		def live():
			return gen == self._gen

		def play(data, rate, onDone=None):
			if live():
				p = self._getPlayer(rate)
				p.feed(data, onDone=onDone)
				if not live():
					p.stop()

		pause = 0  # quiet owed before the next piece of speech
		n = 0
		while n < len(items) and live():
			it = items[n]
			n += 1
			if it[0] == "break":
				pause += it[1]
			elif it[0] == "index":
				idx = [it[1]]
				while n < len(items) and items[n][0] == "index":
					idx.append(items[n][1])
					n += 1

				def reached(idx=idx):
					if live():
						for i in idx:
							synthIndexReached.notify(synth=self, index=i)

				play(pend or bytes(2 * (pendRate // 1000)), pendRate, reached)
				pend = b""
			else:
				_text, voice, options, text, rate = it
				for attempt in range(3):
					e = self._engine(voice)
					if not live():
						return
					self._busy = e
					try:
						q = self._sound = e.start(options, text)
					except OSError:
						if attempt == 2:
							raise
						continue
					if not live():
						e.stop()
					first = True
					while (c := q.get()) and c is not core.DIED and live():
						sr, data = c
						if pend:
							play(pend, pendRate)
							pend = b""
						if pause:
							play(bytes(2 * int(sr * pause / 1000)), sr)
							pause = 0
						if not first:  # after the first sound, join small pieces that are already waiting
							while len(data) < sr // 5 and not q.empty():
								c = q.get()
								if not c or c is core.DIED:
									break
								data += c[1]
						first = False
						keep = 2 * (sr // 100)  # the last hundredth of a second waits, in case an index follows
						if len(data) > keep:
							play(data[:-keep], sr)
							data = data[-keep:]
						pend, pendRate = data, sr
						if not c or c is core.DIED:
							break
					if c is not core.DIED or not first:
						break  # spoken; an engine that ended before its first sound is replaced, and the text tried again
				else:
					log.error("Tahoe speech: %s could not speak; its engine stopped three times" % voice)
				self._busy = None
				if not live():
					return
				# the engines end each text with a pause of their own; that is trimmed, and a shorter one put back
				end = text.rstrip("\"')]}»”’ ")[-1:]
				pause += (180 if end in ".!?…。！？" else 90 if end in ",;:，、；：" else 0) / max(rateFactor(rate), 0.7) if end else 0
		if not live():
			return
		if pend:
			play(pend, pendRate)
		if pause:
			play(bytes(2 * int(pendRate * pause / 1000)), pendRate)
		if self._player and live():
			self._player.idle()
		if live():
			synthDoneSpeaking.notify(synth=self)


def _simple(id):
	if id in LIMITS:

		def put(self, v):
			self._put(id, v)
	else:

		def put(self, v):
			self._now[id] = v if isinstance(v, bool) else str(v).lower() in ("true", "1", "yes", "on")

	def get(self):
		return self._now.get(id, next(d[id] for d in DEFAULTS.values() if id in d))

	return get, put


for _id in sorted({k for d in DEFAULTS.values() for k in d} - {"style"}):
	_g, _s = _simple(_id)
	setattr(SynthDriver, "_get_" + _id, _g)
	setattr(SynthDriver, "_set_" + _id, _s)
	setattr(SynthDriver, _id, property(_g, _s))


# ---- NVDA's own windows
def _speechPanels():
	for w in wx.GetTopLevelWindows():
		for p in list(getattr(w, "catIdToInstanceMap", {}).values()):
			v = getattr(p, "voicePanel", None)
			if v and hasattr(v, "sizerDict"):
				yield v


def _refresh(synth, what):
	"""The lists and sliders depend on the family, language and voice. NVDA only expects that of the voice, so the rest is done here."""
	import synthDriverHandler

	if synthDriverHandler.getSynth() is not synth:
		return
	open_ = False
	for panel in _speechPanels():
		try:
			open_ = True
			_rebuild(panel, synth, what)
		except Exception:
			log.error("Tahoe speech: the speech settings could not be updated", exc_info=True)
	if what != "voice" or not open_:
		synthDriverHandler.changeVoice(synth, None)  # settings ring and voice dictionary
	if not open_:  # changed with the settings ring, which saves only the one setting
		synth.saveSettings()


def _rebuild(panel, synth, what):
	keep = CHOICES[: CHOICES.index(what) + 1] if what in CHOICES else ("family",)
	focus = wx.Window.FindFocus()
	again = None
	box = panel.settingsSizer
	for id in list(panel.sizerDict):
		if id in keep:
			continue
		part = panel.sizerDict.pop(id)
		if isinstance(part, wx.Sizer):
			if focus and any(c.GetWindow() is focus for c in part.GetChildren()):
				again = id
			part.Clear(True)
			box.Remove(part)
		else:
			if focus is part:
				again = id
			box.Detach(part)
			part.Destroy()
	if what not in CHOICES:  # voices came or went, and a family may have with them
		panel._familys = list(synth.availableFamilys.values())
		panel.familyList.Set([x.displayName for x in panel._familys])
		panel.familyList.SetSelection([x.id for x in panel._familys].index(synth.family))
	panel.lastControl = getattr(panel, keep[-1] + "List")
	panel.updateDriverSettings(changedSetting=keep[-1])
	if again in panel.sizerDict:
		for end in ("List", "Slider", "Checkbox"):
			if c := getattr(panel, again + end, None):
				c.SetFocus()
				break
	panel._sendLayoutUpdatedEvent()
