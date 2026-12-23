/*
 * menu.cpp - the menu, drawn in RAM and shown on a frame buffer page of its own (core 0).
 *
 * The emulated machine is paused while the menu is open.  Each page is rebuilt from the
 * settings whenever it is drawn (BuildPage); Change() and Activate() do the work.  File
 * choices call machine_request_disk() / machine_request_prg(); both run their SD card
 * work on this core (see machine.c).
 *
 * License: GPL-3.0-or-later (part of x16metal)
 */
#include "menu.h"
#include "about.h"
#include "lang.h"
#include "hdmi_aspect.h"
#include "hosttime.h"
#include "net/network.h"
#include "midiio.h"
#include "net/modem.h"
#include <circle/timer.h>
#include <fatfs/ff.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <strings.h>
extern "C" {
#include "machine.h"
#include "audio.h"
#include "joystick.h"
#include "platform.h"
#include "cardguard.h"
#include "midicard.h"
#include "serialcard.h"
}

int g_lang = 0;

static const u32 C_BG = 0xFF101830, C_FG = 0xFFE0E0E0, C_SEL = 0xFF3060C0, C_HI = 0xFFFFD040,
                 C_DIM = 0xFF90A0B0, C_TITLE = 0xFF204080, C_OK = 0xFF60E080, C_WARN = 0xFFFF8060;

enum { T_WEBPASS, T_HOSTNAME, T_SSID, T_PSK };  /* what a text is asked for */

enum {                                    /* rows */
	R_RESUME = 1, R_DISK, R_PRG, R_RESET, R_REBOOT,
	R_EJECT, R_CART, R_CART_EJECT, R_FAST, R_RUN, R_CACHE,
	R_RAM, R_CPU, R_KEYMAP, R_MIDLINE, R_YMIRQ,
	R_ASPECT, R_SCAN, R_SYNC, R_AUDIO, R_VOLUME,
	R_PORT1, R_PORT2, R_PORT3, R_PORT4, R_PADTEST, R_MAP1, R_MAP2, R_MAP3, R_MAP4,
	R_NETMODE, R_WIFI, R_TIMENET, R_DATE, R_TZ, R_DST, R_WEB, R_WEBPASS, R_HOSTNAME,
	R_MIDI, R_MIDIOUT, R_SF2, R_MIDIVOL, R_SERIAL,
	R_LANG, R_CLOCK, R_THERM, R_LOG, R_ABOUT
};

CX16Menu::CX16Menu(CX16Display *d, CX16Input *i, TSettings *s, const char *cfg)
:	m_pDisplay(d), m_pInput(i), m_pSet(s), m_pCfg(cfg),
	m_bOpen(FALSE), m_bDirty(FALSE), m_bReboot(FALSE), m_bNeedReset(false), m_bNeedReboot(false),
	m_Screen(ScrPage), m_Page(PgHome), m_nSel(0), m_nTop(0), m_nLastTick(0), m_nRows(0),
	m_Browse(BrowseImage), m_pEntries(0), m_nEntries(0), m_nTextMax(0), m_nTextFor(0), m_TextBack(ScrPage),
	m_nPadSel(0), m_nPadStep(0), m_nPadHeld(0), m_pWiFi(0), m_nWiFi(0)
{
	memset(&Info, 0, sizeof Info);
	memset(m_PageSel, 0, sizeof m_PageSel);
	m_Status[0] = m_Dir[0] = 0;
	g_lang = s->lang;
}

void CX16Menu::Open(void)
{
	machine_request_pause(true);
	while (!machine_is_paused()) {          /* the machine acknowledges at a frame boundary */
		machine_service_io();               /* it may be waiting for data from the SD card */
		m_pDisplay->Poll();                 /* keep frames flowing so the renderers cannot block it */
		asm volatile("yield");
	}
	m_bOpen = TRUE;
	m_Status[0] = 0;
	m_pInput->SetMenuMode(TRUE);
	m_pDisplay->ShowMenu(TRUE);
	m_Page = PgHome;
	m_nSel = 0;
	GoPage(PgHome);
}

void CX16Menu::Close(void)
{
	Save();
	m_bOpen = FALSE;
	m_pInput->SetMenuMode(FALSE);
	free(m_pEntries);
	m_pEntries = 0;
	free(m_pWiFi);
	m_pWiFi = 0;
	if (m_bNeedReset) {
		m_bNeedReset = false;
		machine_request_reset();
	}
	m_pDisplay->ShowMenu(FALSE);
	machine_request_pause(false);
}

void CX16Menu::Save(void)
{
	if (!SettingsSave(m_pSet, m_pCfg)) {
		Status("%s", L("No se han podido guardar los ajustes en la tarjeta", "The settings could not be saved on the card"));
	}
}

void CX16Menu::Status(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(m_Status, sizeof m_Status, fmt, ap);
	va_end(ap);
	m_bDirty = TRUE;
}

/* ---- pages -------------------------------------------------------------------- */

void CX16Menu::AddRow(int id, TKind kind, const char *label, const char *help, const char *fmt, va_list ap)
{
	if (m_nRows >= MAX_ROWS) return;
	TRow *r = &m_Rows[m_nRows++];
	r->id = id;
	r->kind = kind;
	r->help = help;
	snprintf(r->label, sizeof r->label, "%s", label);
	r->value[0] = 0;
	if (fmt) vsnprintf(r->value, sizeof r->value, fmt, ap);
}
void CX16Menu::Info_(const char *label, const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); AddRow(0, KInfo, label, "", fmt, ap); va_end(ap);
}
void CX16Menu::Action(int id, const char *label, const char *help, const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); AddRow(id, KAction, label, help, fmt, ap); va_end(ap);
}
void CX16Menu::Value(int id, const char *label, const char *help, const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt); AddRow(id, KValue, label, help, fmt, ap); va_end(ap);
}

static const char *base_name(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

static const char *on_off(int v) { return v ? L("sí", "on") : L("no", "off"); }

void CX16Menu::BuildPage(void)
{
	const TSettings *s = m_pSet;
	const char *disk = !s->disk[0] ? L("(ninguno)", "(none)") : !strcmp(s->disk, DISK_CARD) ? L("la tarjeta de la Pi", "the Pi's card") : base_name(s->disk);
	char buf[64];
	m_nRows = 0;
	switch (m_Page) {
	case PgHome:
		Action(R_RESUME, L("Seguir", "Resume"), L("Vuelve al X16 donde estaba. También con Esc o F12.", "Back to the X16. Esc and F12 do the same."));
		Action(R_DISK, L("Elegir disco...", "Choose disk..."), L("Una imagen .img: el X16 arranca de nuevo con ella.", "A .img image: the X16 starts again with it."), "%s", disk);
		Action(R_PRG, L("Cargar un programa .PRG...", "Load a .PRG program..."), L("Reinicia el X16, lo carga y lo ejecuta.", "Resets the X16, loads the program and runs it."));
		Action(R_RESET, L("Reiniciar el X16", "Reset the X16"), L("Como el botón de reset.", "Like the reset button."));
		Action(R_REBOOT, L("Reiniciar la Raspberry", "Restart the Raspberry"),
		       L("Guarda los ajustes y arranca todo de nuevo.", "Saves the settings and starts everything again."), "%s",
		       m_bNeedReboot ? L("hace falta para aplicar cambios", "needed to apply changes") : "");
		if (m_bNeedReset) Info_("", "%s", L("Al salir, el X16 se reiniciará para aplicar los cambios.", "On leaving, the X16 resets to apply the changes."));
		if (machine_cart_info(buf, 33)) Info_(L("Cartucho", "Cartridge"), "%s", buf);
		if (Info.temp) {
			Info_(L("Temperatura y reloj", "Temperature and clock"), L("%u °C, %u MHz%s", "%u °C, %u MHz%s"), Info.temp, Info.mhz,
			      Info.hot ? L(" (limitado por calor)", " (limited by heat)") : "");
			Info_(L("Carga de los núcleos", "Load of the cores"), L("máquina %u%%, vídeo %u%% y %u%%", "machine %u%%, video %u%% and %u%%"),
			      Info.load[0], Info.load[1], Info.load[2]);
		}
		break;

	case PgDisks:
		Action(R_DISK, L("Disco (tarjeta SD del X16)...", "Disk (the X16's SD card)..."), L("Una imagen .img: el X16 arranca de nuevo con ella.", "A .img image: the X16 starts again with it."), "%s", disk);
		Action(R_EJECT, L("Quitar el disco", "Eject the disk"), L("El X16 se queda sin tarjeta SD.", "The X16 is left without an SD card."));
		Action(R_CART, L("Cartucho (.crt)...", "Cartridge (.crt)..."), L("Se mete al reiniciar el X16 y se queda puesto.", "Goes in with a reset of the X16 and stays there."), "%s",
		       s->cart[0] ? base_name(s->cart) : L("(ninguno)", "(none)"));
		Action(R_CART_EJECT, L("Quitar el cartucho", "Remove the cartridge"), L("Y reinicia el X16 al salir.", "And resets the X16 on leaving."));
		Action(R_PRG, L("Cargar un programa .PRG...", "Load a .PRG program..."), L("Reinicia el X16, lo carga y lo ejecuta.", "Resets the X16, loads the program and runs it."));
		Value(R_RUN, L("Ejecutar al cargar un .PRG", "Run after loading a .PRG"), L("Escribe RUN después de cargarlo.", "Types RUN once it is loaded."), "%s", on_off(s->run_prg));
		Value(R_FAST, L("Carga rápida", "Fast loading"), L("Con un LOAD desde BASIC, el X16 corre todo lo que puede.", "During a LOAD from BASIC the X16 runs as fast as it can."), "%s", on_off(s->fast_load));
		Value(R_CACHE, L("Memoria para el disco", "Memory for the disk"), L("La imagen se guarda en la RAM de la Pi. Al reiniciar la Raspberry.", "The image is kept in the Pi's RAM. After restarting the Raspberry."), "%d MB", s->cache_mb);
		if (machine_disk_attached()) Info_(L("Disco en memoria", "Disk in memory"), "%u %%", machine_disk_cache_percent());
		break;

	case PgMachine:
		Value(R_RAM, L("RAM por bancos", "Banked RAM"), L("512 KB de fábrica, 2 MB como mucho. El X16 se reinicia.", "512 KB as shipped, 2 MB at most. The X16 resets."), "%d KB", s->ram_banks * 8);
		Value(R_CPU, L("Procesador", "Processor"), L("Los X16 nuevos llevan el 65C816; casi todo se hizo para el 65C02.", "Newer X16s have the 65C816; almost everything was made for the 65C02."), "%s", s->cpu816 ? "65C816" : "65C02");
		Value(R_KEYMAP, L("Teclado", "Keyboard"), L("Idioma del teclado en el X16, como con F9.", "Keyboard layout in the X16, as with F9."), "%s", g_keymaps[s->keymap]);
		Value(R_MIDLINE, L("Efectos a mitad de línea", "Effects in mid-line"), L("Para demos que cambian colores dentro de una línea. Gasta más.", "For demos that change colours inside a line. Costs more."), "%s", on_off(s->midline));
		Value(R_YMIRQ, L("Interrupción del YM2151", "YM2151 interrupt"), L("Pocos programas la usan. Gasta más.", "Few programs use it. Costs more."), "%s", on_off(s->ym_irq));
		break;

	case PgPicture:
		Value(R_ASPECT, L("Formato de la imagen", "Aspect of the picture"), L("Lo que se le dice al televisor. En 16:9 estira la imagen.", "What the display is told. 16:9 stretches the picture."), "%s", s->video_mode ? "16:9" : "4:3");
		Value(R_SCAN, L("Líneas de barrido", "Scan lines"), L("Oscurece una de cada dos líneas, como un monitor de tubo.", "Darkens every second line, like a tube monitor."), "%s",
		      s->scanlines == 0 ? L("no", "off") : s->scanlines == 1 ? L("suaves", "soft") : L("fuertes", "strong"));
		Value(R_SYNC, L("Velocidad", "Speed"), L("Seguir a la pantalla: sin tirones, un 0,8 % más deprisa.", "Following the display: smooth, 0.8 % faster."), "%s",
		      s->sync_video ? L("la de la pantalla (suave)", "follow the display (smooth)") : L("exacta (59,52 Hz)", "exact (59.52 Hz)"));
		Value(R_AUDIO, L("Salida de sonido", "Sound output"), L("Al reiniciar la Raspberry.", "After restarting the Raspberry."), "%s", s->hdmi_audio ? "HDMI" : L("clavija de 3,5 mm", "3.5 mm jack"));
		Value(R_VOLUME, L("Volumen", "Volume"), L("Volumen general del emulador.", "Overall volume of the emulator."), "%d %%", s->volume);
		if (Info.refresh_us) Info_(L("Refresco de la pantalla", "Refresh of the display"), "%u.%02u Hz", 1000000 / Info.refresh_us, 100000000u / Info.refresh_us % 100);
		break;

	case PgPads:
		for (int i = 0; i < CX16Input::PADS; i++) {
			snprintf(buf, sizeof buf, L("Mando USB %d", "USB pad %d"), i + 1);
			if (!m_pInput->PadPresent((unsigned) i)) {
				Value(R_PORT1 + i, buf, L("Puerto del X16 en el que entra.", "X16 port that it goes to."), s->pad_port[i] ? L("puerto %d (no conectado)", "port %d (not connected)") : L("ninguno (no conectado)", "none (not connected)"), s->pad_port[i]);
			} else {
				Value(R_PORT1 + i, buf, L("Puerto del X16 en el que entra.", "X16 port that it goes to."), s->pad_port[i] ? L("puerto %d   (USB %04X:%04X)", "port %d   (USB %04X:%04X)") : L("ninguno", "none"), s->pad_port[i],
				      m_pInput->PadId((unsigned) i) >> 16, m_pInput->PadId((unsigned) i) & 0xFFFF);
			}
		}
		Action(R_PADTEST, L("Probar los mandos...", "Test the pads..."), L("Enseña lo que llega de cada uno.", "Shows what comes from each one."));
		for (int i = 0; i < CX16Input::PADS; i++) {
			if (!m_pInput->PadPresent((unsigned) i)) continue;
			bool own = false;
			for (int j = 0; j < PADMAPS; j++) own |= s->padmap[j].id && s->padmap[j].id == m_pInput->PadId((unsigned) i);
			snprintf(buf, sizeof buf, L("Asignar botones del mando %d...", "Assign the buttons of pad %d..."), i + 1);
			Action(R_MAP1 + i, buf, L("Pide los ocho botones uno a uno. Vale para todos los mandos iguales.", "Asks for the eight buttons one by one. Counts for all pads of that kind."), "%s",
			       own ? L("a medida", "own") : L("los normales", "standard"));
		}
		break;

	case PgNet: {
		const CNetworkManager *net = CNetworkManager::Get();
		static const char *const M_ES[4] = { "apagada", "automática", "WiFi", "cable" }, *const M_EN[4] = { "off", "automatic", "WiFi", "cable" };
		static const char *const D_ES[4] = { "no", "Europa", "siempre", "EE. UU." }, *const D_EN[4] = { "no", "Europe", "always", "USA" };
		Value(R_NETMODE, L("Red de la Raspberry", "Network of the Raspberry"), L("Automática: WiFi si hay una red guardada; si no, el cable. Al reiniciar.", "Automatic: WiFi if a network is saved, otherwise the cable. After restarting."), "%s", L(M_ES[s->net_mode], M_EN[s->net_mode]));
		Info_(L("Estado", "State"), "%s", net ? net->GetStateText() : "");
		Action(R_WIFI, L("Elegir red WiFi...", "Choose WiFi network..."), L("Busca las redes y guarda la contraseña en la tarjeta. Hace falta un teclado.", "Looks for networks and saves the password on the card. Needs a keyboard."));
		Value(R_WEB, L("Página web", "Web page"), L("Para pasar ficheros desde el ordenador o el móvil. Al reiniciar.", "To move files from a computer or phone. After restarting."), "%s",
		      s->web == 0 ? L("no", "off") : s->web == 1 ? L("sí", "on") : L("solo leer", "read only"));
		Action(R_WEBPASS, L("Contraseña de la web...", "Password of the web page..."), L("Vacía: entra cualquiera que esté en tu red.", "Empty: anyone in your network can enter."), "%s", s->web_password[0] ? "********" : L("(sin contraseña)", "(no password)"));
		Action(R_HOSTNAME, L("Nombre en la red...", "Name in the network..."), L("La página responde también en http://nombre.local/", "The page also answers at http://name.local/"), "%s", s->hostname);
		Value(R_TIMENET, L("Hora por internet", "Time from the internet"), L("Pone el reloj del X16 al conectar. Al reiniciar.", "Sets the X16's clock when connected. After restarting."), "%s", on_off(s->time_net));
		Value(R_TZ, L("Zona horaria", "Time zone"), L("Diferencia con la hora universal, sin contar el horario de verano.", "Difference to universal time, without summer time."), "UTC%c%d:%02d", s->tz < 0 ? '-' : '+', abs(s->tz) / 60, abs(s->tz) % 60);
		Value(R_DST, L("Horario de verano", "Summer time"), L("Las fechas del cambio.", "The dates of the change."), "%s", L(D_ES[s->dst], D_EN[s->dst]));
		break;
	}

	case PgCards:
		if (s->midi_addr) snprintf(buf, sizeof buf, L("en $%04X", "at $%04X"), s->midi_addr);
		else snprintf(buf, sizeof buf, "%s", L("no", "off"));
		Value(R_MIDI, L("Tarjeta MIDI", "MIDI card"), L("Dirección en el X16; $9F60 es la habitual. El X16 se reinicia.", "Address in the X16; $9F60 is the usual one. The X16 resets."), "%s", buf);
		if (s->midi_addr) {
			Value(R_MIDIOUT, L("Salida MIDI externa", "External MIDI output"), L("USB: un aparato MIDI. GPIO14: patilla 8, a 31250 baudios (al reiniciar).", "USB: a MIDI device. GPIO14: pin 8, at 31250 baud (after restarting)."), "%s",
			      s->midi_out == MIDI_TO_SYNTH ? L("el sintetizador", "the synthesizer") : s->midi_out == MIDI_TO_USB ? "USB" : "GPIO14");
			Action(R_SF2, L("Sonidos del sintetizador...", "Sounds of the synthesizer..."), L("Un banco de sonidos General MIDI (.sf2) de la tarjeta SD.", "A General MIDI sound font (.sf2) of the SD card."), "%s (%s)", base_name(s->sf2), CMIDIIO::Get()->State());
			Value(R_MIDIVOL, L("Volumen del sintetizador", "Volume of the synthesizer"), L("Frente al resto del sonido.", "Against the rest of the sound."), "%d %%", s->midi_volume);
			if (CMIDIIO::Get()->HasUSB()) Info_("MIDI USB", "%s", L("conectado", "connected"));
		}
		if (s->ser_addr) snprintf(buf, sizeof buf, L("en $%04X", "at $%04X"), s->ser_addr);
		else snprintf(buf, sizeof buf, "%s", L("no", "off"));
		Value(R_SERIAL, L("Tarjeta serie y de red", "Serial and network card"), L("La de TexElec: módem (órdenes AT) y puerto serie. $9FE0 es la habitual.", "TexElec's: modem (AT commands) and serial port. $9FE0 is the usual one."), "%s", buf);
		if (s->ser_addr) {
			Info_(L("Módem", "Modem"), "%s", CModem::Get()->Online() ? CModem::Get()->Peer() : CNetworkManager::Get()->IsRunning() ? L("sin llamada", "no call") : L("la red de la Pi no está conectada", "the Pi's network is not connected"));
		}
		break;

	case PgSystem: {
		Value(R_LANG, L("Idioma", "Language"), L("Del menú.", "Of the menu."), "%s", L("español", "English"));
		uint8_t d[7];
		if (HostTimeValid()) HostTimeGet(d);
		else machine_get_rtc(d);
		Action(R_DATE, L("Fecha y hora del X16...", "Date and time of the X16..."), L("La Pi no tiene pila: sin red hay que ponerla cada vez.", "The Pi has no battery: without network it must be set each time."),
		       "%02u/%02u/20%02u %02u:%02u", d[2], d[1], d[0], d[4], d[5]);
		Value(R_CLOCK, L("Reloj de la Raspberry", "Clock of the Raspberry"), L("Automático: solo lo que pide el programa; así se calienta menos.", "Automatic: only what the program needs, so it stays cooler."), "%s",
		      s->clock_mode == 0 ? L("automático", "automatic") : s->clock_mode == 1 ? L("el mínimo", "minimum") : L("el máximo", "maximum"));
		if (s->therm_limit) Value(R_THERM, L("Límite de temperatura", "Temperature limit"), L("Al llegar, baja el reloj por pasos.", "From there on, the clock goes down in steps."), "%d °C", s->therm_limit);
		else Value(R_THERM, L("Límite de temperatura", "Temperature limit"), L("Al llegar, baja el reloj por pasos.", "From there on, the clock goes down in steps."), "%s", L("no", "off"));
		Value(R_LOG, L("Registro (x16/temp.csv)", "Log (x16/temp.csv)"), L("Temperatura, reloj y carga cada 10 segundos.", "Temperature, clock and load every 10 seconds."), "%s", on_off(s->therm_log));
		Action(R_ABOUT, L("Acerca de x16metal...", "About x16metal..."), L("Quién lo ha hecho, agradecimientos y licencia.", "Who made it, thanks and licence."),
		       "%s", Info.version ? Info.version : "");
		if (Info.temp) Info_(L("Temperatura y reloj", "Temperature and clock"), "%u °C, %u MHz (%u-%u)", Info.temp, Info.mhz, Info.minMHz, Info.maxMHz);
		Info_(L("Cuadros", "Frames"), "%llu (%s)", (unsigned long long) machine_frames(), machine_has_renderers() ? L("2 dibujantes", "2 renderers") : "!");
		break;
	}
	}
}

void CX16Menu::GoPage(int page)
{
	m_PageSel[m_Page] = m_nSel;
	m_Page = (page + PgCount) % PgCount;
	m_Screen = ScrPage;
	m_Status[0] = 0;
	BuildPage();
	while (m_nRows == 0) {                       /* (a page without rows: not in this version) */
		m_Page = (m_Page + 1) % PgCount;
		BuildPage();
	}
	m_nSel = m_PageSel[m_Page];
	if (m_nSel >= m_nRows) m_nSel = 0;
	m_nTop = 0;
	m_bDirty = TRUE;
}

void CX16Menu::Back(void)
{
	m_pInput->SetPadCapture(FALSE);
	m_nSel = m_PageSel[m_Page];
	GoPage(m_Page);
}

static int cycle(int v, int dir, int lo, int hi)  /* one more or less, going round */
{
	v += dir;
	return v > hi ? lo : v < lo ? hi : v;
}

/* the expansion slots: $9F60-$9FAF and $9FC0-$9FFF ($9FB0 is the emulator's); 0 = no card */
static int next_address(int a, int dir, int taken)
{
	static const int A[10] = { 0, 0x9f60, 0x9f70, 0x9f80, 0x9f90, 0x9fa0, 0x9fc0, 0x9fd0, 0x9fe0, 0x9ff0 };
	int i = 0;
	for (int k = 0; k < 10; k++) if (A[k] == a) i = k;
	do {
		i = cycle(i, dir, 0, 9);
	} while (A[i] && A[i] == taken);
	return A[i];
}

void CX16Menu::Cards(void)
{
	midicard_configure((unsigned) m_pSet->midi_addr, m_pSet->midi_out, (unsigned) m_pSet->midi_volume);
	serialcard_configure((unsigned) m_pSet->ser_addr);
	m_bNeedReset = true;
}

void CX16Menu::Change(int id, int dir)
{
	TSettings *s = m_pSet;
	int step = dir ? dir : 1;                 /* Enter: the next one */
	switch (id) {
	case R_FAST: s->fast_load ^= 1; machine_set_fast_load(s->fast_load); break;
	case R_RUN: s->run_prg ^= 1; break;
	case R_CACHE: s->cache_mb = step > 0 ? (s->cache_mb >= 512 ? 64 : s->cache_mb * 2) : (s->cache_mb <= 64 ? 512 : s->cache_mb / 2); m_bNeedReboot = true; break;
	case R_RAM:
		s->ram_banks = step > 0 ? (s->ram_banks >= 256 ? 64 : s->ram_banks * 2) : (s->ram_banks <= 64 ? 256 : s->ram_banks / 2);
		machine_set_ram((unsigned) s->ram_banks);
		m_bNeedReset = true;
		break;
	case R_CPU: s->cpu816 ^= 1; machine_set_options(s->cpu816, s->midline, s->ym_irq); m_bNeedReset = true; break;
	case R_KEYMAP:
		s->keymap = cycle(s->keymap, step, 0, 27);
		machine_set_keymap((unsigned) s->keymap);
		m_pInput->SetLayout(s->keymap);
		m_bNeedReset = true;
		break;
	case R_MIDLINE: s->midline ^= 1; machine_set_options(s->cpu816, s->midline, s->ym_irq); break;
	case R_YMIRQ: s->ym_irq ^= 1; machine_set_options(s->cpu816, s->midline, s->ym_irq); break;
	case R_ASPECT:                            /* same 640x480 picture; only the InfoFrame flag changes, no reboot */
		s->video_mode ^= 1;
		if (!HdmiAspectApply((unsigned) s->video_mode)) {
			Status("%s", L("La salida HDMI no lo admite (¿modo DVI?)", "The HDMI output does not take it (DVI mode?)"));
		}
		break;
	case R_SCAN: s->scanlines = cycle(s->scanlines, step, 0, 2); machine_set_scanlines((unsigned) s->scanlines); break;
	case R_SYNC:
		s->sync_video ^= 1;
		if (s->sync_video) m_pDisplay->SyncToDisplay(); else m_pDisplay->SyncOff();
		break;
	case R_AUDIO: s->hdmi_audio ^= 1; m_bNeedReboot = true; break;
	case R_VOLUME:
		if (!dir) break;
		s->volume += dir * 5;
		s->volume = s->volume < 0 ? 0 : s->volume > 100 ? 100 : s->volume;
		audio_set_volume((unsigned) s->volume);
		break;
	case R_PORT1: case R_PORT2: case R_PORT3: case R_PORT4: {
		int i = id - R_PORT1, old = s->pad_port[i], port = cycle(old, step, 0, 4);
		for (int j = 0; j < 4; j++) {     /* the other pad that had it takes the old one */
			if (j != i && port && s->pad_port[j] == port) s->pad_port[j] = old;
		}
		s->pad_port[i] = port;
		for (unsigned p = 0; p < 4; p++) machine_post_pad(p, false, 0);
		for (unsigned j = 0; j < 4; j++) {
			if (s->pad_port[j] && m_pInput->PadPresent(j)) machine_post_pad((unsigned) s->pad_port[j] - 1, true, 0);
		}
		break;
	}
	case R_NETMODE: s->net_mode = cycle(s->net_mode, step, 0, 3); m_bNeedReboot = true; break;
	case R_WEB: s->web = cycle(s->web, step, 0, 2); m_bNeedReboot = true; break;
	case R_TIMENET: s->time_net ^= 1; m_bNeedReboot = true; break;
	case R_TZ: s->tz = cycle(s->tz / 30, step, -24, 28) * 30; HostTimeZone(s->tz, s->dst); break;
	case R_DST: s->dst = cycle(s->dst, step, 0, 3); HostTimeZone(s->tz, s->dst); break;
	case R_MIDI:
		s->midi_addr = next_address(s->midi_addr, step, s->ser_addr);
		if (s->midi_addr && !midicard_has_sounds()) CMIDIIO::Get()->LoadSounds(s->sf2);
		Cards();
		break;
	case R_SERIAL: s->ser_addr = next_address(s->ser_addr, step, s->midi_addr); Cards(); break;
	case R_MIDIOUT:
		if (s->midi_out == MIDI_TO_GPIO14) m_bNeedReboot = true;
		s->midi_out = cycle(s->midi_out, step, 0, 2);
		if (s->midi_out == MIDI_TO_GPIO14) m_bNeedReboot = true;
		Cards();
		break;
	case R_MIDIVOL:
		if (!dir) break;
		s->midi_volume += dir * 5;
		s->midi_volume = s->midi_volume < 0 ? 0 : s->midi_volume > 100 ? 100 : s->midi_volume;
		midicard_volume((unsigned) s->midi_volume);
		break;
	case R_LANG: g_lang = s->lang ^= 1; break;
	case R_CLOCK: s->clock_mode = cycle(s->clock_mode, step, 0, 2); break;
	case R_THERM:
		s->therm_limit = step > 0 ? (s->therm_limit == 0 ? 65 : s->therm_limit >= 80 ? 0 : s->therm_limit + 5)
		                          : (s->therm_limit == 0 ? 80 : s->therm_limit <= 65 ? 0 : s->therm_limit - 5);
		break;
	case R_LOG: s->therm_log ^= 1; break;
	}
	m_bDirty = TRUE;
}

void CX16Menu::Activate(int id)
{
	m_PageSel[m_Page] = m_nSel;
	switch (id) {
	case R_RESUME: Close(); break;
	case R_DISK: StartBrowse(BrowseImage); break;
	case R_PRG: StartBrowse(BrowsePrg); break;
	case R_CART: StartBrowse(BrowseCart); break;
	case R_RESET: m_bNeedReset = true; Close(); break;
	case R_REBOOT: Save(); m_bReboot = TRUE; break;
	case R_EJECT:
		m_pSet->disk[0] = 0;
		machine_request_disk("");
		Status("%s", L("Disco quitado", "Disk ejected"));
		break;
	case R_CART_EJECT:
		machine_eject_cart();
		m_pSet->cart[0] = 0;
		m_bNeedReset = true;
		Status("%s", L("Cartucho quitado", "Cartridge removed"));
		break;
	case R_SF2: StartBrowse(BrowseSF2); break;
	case R_WIFI: OpenWiFi(); break;
	case R_WEBPASS: AskText(L("Contraseña de la web", "Password of the web page"), "", 32, T_WEBPASS); break;
	case R_HOSTNAME: AskText(L("Nombre en la red", "Name in the network"), m_pSet->hostname, 32, T_HOSTNAME); break;
	case R_PADTEST: m_Screen = ScrPadTest; m_pInput->SetPadCapture(TRUE); break;
	case R_MAP1: case R_MAP2: case R_MAP3: case R_MAP4:
		m_nPadSel = id - R_MAP1;
		m_nPadStep = 0;
		m_nPadHeld = ~0u;                 /* wait until everything is released */
		m_NewMap.id = m_pInput->PadId((unsigned) m_nPadSel);
		memset(m_NewMap.btn, 255, sizeof m_NewMap.btn);
		m_Screen = ScrPadMap;
		m_pInput->SetPadCapture(TRUE);
		break;
	case R_ABOUT:
		m_nTop = 0;
		m_Screen = ScrAbout;
		break;
	case R_DATE: {
		uint8_t d[7];
		if (HostTimeValid()) HostTimeGet(d);
		else machine_get_rtc(d);
		m_Date[0] = d[2]; m_Date[1] = d[1]; m_Date[2] = d[0] < 25 ? 26 : d[0]; m_Date[3] = d[4]; m_Date[4] = d[5];
		m_nSel = 0;
		m_Screen = ScrDate;
		break;
	}
	}
	m_bDirty = TRUE;
}

/* ---- file browser --------------------------------------------------------------- */

static bool has_ext(const char *name, const char *ext)
{
	size_t n = strlen(name), e = strlen(ext);
	return n > e && strcasecmp(name + n - e, ext) == 0;
}

void CX16Menu::ReadDir(void)
{
	free(m_pEntries);
	m_pEntries = (TEntry *) calloc(MAX_ENTRIES, sizeof(TEntry));
	m_nEntries = m_nSel = m_nTop = 0;
	m_bDirty = TRUE;
	if (!m_pEntries) {
		return;
	}
	if (m_Browse == BrowseImage) {
		snprintf(m_pEntries[m_nEntries].name, sizeof m_pEntries[0].name, "%s",
		         L("La tarjeta de la Pi, entera", "The Pi's card, all of it"));
		m_pEntries[m_nEntries++].special = true;
	}
	if (strlen(m_Dir) > 4) {                  /* not the root of the card: offer ".." */
		strcpy(m_pEntries[m_nEntries].name, "..");
		m_pEntries[m_nEntries++].dir = true;
	}
	int first = m_nEntries;
	DIR dir;
	FILINFO fi;
	plat_card_refresh();
	if (f_opendir(&dir, m_Dir) != FR_OK) {
		Status("%s", L("No se puede abrir la carpeta", "Cannot open the folder"));
		return;
	}
	while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0] && m_nEntries < MAX_ENTRIES) {
		if (fi.fattrib & (AM_HID | AM_SYS)) continue;
		bool isdir = fi.fattrib & AM_DIR, ok = isdir;
		switch (m_Browse) {
		case BrowseImage: ok |= has_ext(fi.fname, ".img") || has_ext(fi.fname, ".iso") || has_ext(fi.fname, ".sdcard"); break;
		case BrowsePrg: ok |= has_ext(fi.fname, ".prg"); break;
		case BrowseCart: ok |= has_ext(fi.fname, ".crt"); break;
		case BrowseSF2: ok |= has_ext(fi.fname, ".sf2"); break;
		}
		if (!ok || strlen(fi.fname) >= sizeof m_pEntries[0].name) continue;
		TEntry *e = &m_pEntries[m_nEntries++];
		strcpy(e->name, fi.fname);
		e->dir = isdir;
		e->size = fi.fsize;
	}
	f_closedir(&dir);
	qsort(m_pEntries + first, (size_t) (m_nEntries - first), sizeof(TEntry), CompareEntries);
	m_nSel = first < m_nEntries ? first : 0;
}

int CX16Menu::CompareEntries(const void *a, const void *b)
{
	const TEntry *x = (const TEntry *) a, *y = (const TEntry *) b;
	return x->dir != y->dir ? (x->dir ? -1 : 1) : strcasecmp(x->name, y->name);
}

void CX16Menu::StartBrowse(TBrowse what)
{
	m_Browse = what;
	const char *dir = what == BrowsePrg ? m_pSet->prg_dir : m_pSet->img_dir;
	const char *file = what == BrowseImage ? m_pSet->disk : what == BrowseCart ? m_pSet->cart : what == BrowseSF2 ? m_pSet->sf2 : "";
	snprintf(m_Dir, sizeof m_Dir, "%s", dir[0] ? dir : "SD:/");
	const char *slash = strrchr(file, '/');   /* (none for the Pi's card) */
	if (what != BrowseImage && slash) {       /* where the present one is */
		snprintf(m_Dir, sizeof m_Dir, "%.*s", (int) (slash - file), file);
	}
	m_Screen = ScrBrowse;
	DIR d;
	plat_card_refresh();
	if (f_opendir(&d, m_Dir) != FR_OK) {      /* folder gone: the root */
		strcpy(m_Dir, "SD:/");
	} else {
		f_closedir(&d);
	}
	m_Status[0] = 0;
	ReadDir();
	for (int i = 0; slash && i < m_nEntries; i++) {
		if (!m_pEntries[i].dir && !m_pEntries[i].special && !strcasecmp(m_pEntries[i].name, slash + 1)) m_nSel = i;
	}
}

void CX16Menu::GoUp(void)
{
	char from[128] = "";
	char *slash = strrchr(m_Dir, '/');
	if (slash) snprintf(from, sizeof from, "%s", slash + 1);
	if (slash && slash > m_Dir + 3) {
		*slash = 0;
	} else {
		strcpy(m_Dir, "SD:/");
	}
	ReadDir();
	for (int i = 0; from[0] && i < m_nEntries; i++) {
		if (m_pEntries[i].dir && !strcasecmp(m_pEntries[i].name, from)) m_nSel = i;
	}
}

/* The Pi's own card becomes the X16's disk. It is lent right here, to be able to say why not. */
void CX16Menu::UseCard(void)
{
	Save();
	machine_request_disk(DISK_CARD);
	for (unsigned i = 0; i < 3000 && !machine_disk_ready(); i++) {   /* (the machine is paused, but attends to this) */
		machine_service_io();
		CTimer::SimpleMsDelay(1);
	}
	if (!plat_card_lent()) {
		m_pSet->disk[0] = 0;
		Status("%s", plat_card_error() == CG_NO_FAT32
		       ? L("La tarjeta tiene que ser FAT32 con tabla de particiones MBR", "The card must be FAT32 with an MBR partition table")
		       : L("No se ha podido leer la tarjeta", "The card could not be read"));
		return;
	}
	strcpy(m_pSet->disk, DISK_CARD);
	m_bNeedReset = false;
	Close();
}

void CX16Menu::Eject(void)
{
	m_pSet->disk[0] = 0;
	machine_request_disk("");
	Save();
}

bool CX16Menu::OpenFile(const char *path)
{
	if (strlen(path) >= sizeof m_pSet->disk) return false;
	if (has_ext(path, ".img")) {
		strcpy(m_pSet->disk, path);
		machine_request_disk(path);
	} else if (has_ext(path, ".prg")) {
		machine_request_prg(path, m_pSet->run_prg);
	} else if (has_ext(path, ".crt")) {
		boolean was = m_bOpen;
		if (!was) Open();                         /* it goes in with the machine stopped */
		bool ok = machine_insert_cart(path);
		snprintf(m_pSet->cart, sizeof m_pSet->cart, "%s", ok ? path : "");
		m_bNeedReset = true;
		if (!was) Close();
		return ok;
	} else {
		return false;
	}
	if (m_bOpen) Close();
	else Save();
	return true;
}

void CX16Menu::ActivateBrowse(void)
{
	if (m_nSel < 0 || m_nSel >= m_nEntries) return;
	TEntry *e = &m_pEntries[m_nSel];
	char path[340];
	size_t n = strlen(m_Dir);
	snprintf(path, sizeof path, "%s%s%s", m_Dir, (n && m_Dir[n - 1] == '/') ? "" : "/", e->name);
	if (e->special) {
		UseCard();
		return;
	}
	if (e->dir && !strcmp(e->name, "..")) {
		GoUp();
		return;
	}
	if (strlen(path) >= sizeof m_pSet->disk) {
		Status("%s", L("Ruta demasiado larga", "The path is too long"));
		return;
	}
	if (e->dir) {
		strcpy(m_Dir, path);
		ReadDir();
		return;
	}
	switch (m_Browse) {
	case BrowseImage:
		strcpy(m_pSet->img_dir, m_Dir);
		strcpy(m_pSet->disk, path);
		machine_request_disk(path);      /* resets the X16 on the new card */
		m_bNeedReset = false;
		Close();
		break;
	case BrowsePrg:
		strcpy(m_pSet->prg_dir, m_Dir);
		machine_request_prg(path, m_pSet->run_prg);
		m_bNeedReset = false;
		Close();
		break;
	case BrowseCart:
		if (machine_insert_cart(path)) {
			strcpy(m_pSet->cart, path);
			m_bNeedReset = true;
			Close();
		} else {
			m_pSet->cart[0] = 0;
			Status("%s", L("No es un cartucho del X16", "Not an X16 cartridge"));
		}
		break;
	case BrowseSF2:
		strcpy(m_pSet->sf2, path);
		CMIDIIO::Get()->LoadSounds(path);
		Back();
		break;
	}
}

/* ---- text entry ------------------------------------------------------------------- */

void CX16Menu::AskText(const char *title, const char *text, unsigned max, int purpose)
{
	snprintf(m_TextTitle, sizeof m_TextTitle, "%s", title);
	snprintf(m_Text, sizeof m_Text, "%s", text);
	m_nTextMax = max < sizeof m_Text - 1 ? max : sizeof m_Text - 1;
	m_nTextFor = purpose;
	m_TextBack = m_Screen;
	m_Screen = ScrText;
	m_pInput->SetTextMode(TRUE);
	m_bDirty = TRUE;
}

void CX16Menu::StepText(void)
{
	int c;
	while (m_Screen == ScrText && (c = m_pInput->GetChar()) != 0) {
		size_t n = strlen(m_Text);
		m_bDirty = TRUE;
		if (c == 13 || c == 27) {
			m_pInput->SetTextMode(FALSE);
			m_Screen = m_TextBack;
			if (c == 13) TextDone();
		} else if (c == 8) {
			if (n) m_Text[n - 1] = 0;
		} else if (c < 127 && n < m_nTextMax) {   /* (names and passwords: plain ASCII) */
			m_Text[n] = (char) c;
			m_Text[n + 1] = 0;
		}
	}
	TNavKey k;
	while (m_Screen == ScrText && (k = m_pInput->GetNav()) != NavNone) {
		if (k == NavBack) {                       /* a pad's B: never stuck here without a keyboard */
			m_pInput->SetTextMode(FALSE);
			m_Screen = m_TextBack;
			m_bDirty = TRUE;
		}
	}
}

void CX16Menu::TextDone(void)
{
	switch (m_nTextFor) {
	case T_WEBPASS: snprintf(m_pSet->web_password, sizeof m_pSet->web_password, "%s", m_Text); break;
	case T_HOSTNAME: {
		unsigned n = 0;                           /* letters, digits and hyphens */
		for (const char *p = m_Text; *p; p++) {
			if (strchr("0123456789-", *p) || ((*p | 32) >= 'a' && (*p | 32) <= 'z')) m_pSet->hostname[n++] = *p;
		}
		m_pSet->hostname[n] = 0;
		if (!n) strcpy(m_pSet->hostname, "x16metal");
		m_bNeedReboot = true;
		break;
	}
	case T_SSID:
		if (!CWiFiConfig::IsValidSSID(m_Text)) break;
		snprintf(m_WiFiSSID, sizeof m_WiFiSSID, "%s", m_Text);
		m_bWiFiHidden = true;
		AskText(L("Contraseña de la red (vacía si no tiene)", "Password of the network (empty if none)"), "", WIFI_PSK_MAX, T_PSK);
		m_TextBack = ScrWiFi;
		break;
	case T_PSK: WiFiConnect(m_WiFiSSID, m_Text, m_bWiFiHidden); break;
	}
}

/* ---- WiFi ------------------------------------------------------------------------------- */

void CX16Menu::OpenWiFi(void)
{
	CNetworkManager *net = CNetworkManager::Get();
	DrawFrame(L("Red WiFi", "WiFi network"));
	m_pDisplay->Text(16, 90, L("Buscando redes...", "Looking for networks..."), C_FG, C_BG);
	m_pDisplay->Present();

	if (!m_pWiFi) m_pWiFi = (TWiFiRow *) calloc(MAX_WIFI + WIFI_MAX_NETWORKS + 1, sizeof(TWiFiRow));
	TWiFiScanEntry *scan = new TWiFiScanEntry[MAX_WIFI];
	unsigned n = 0;
	const char *error = "";
	if (!m_pWiFi || !net->ScanWiFi(scan, MAX_WIFI, &n, &error)) {
		Status("%s", error);
		n = 0;
		if (!m_pWiFi || !CNetworkManager::ModelHasWiFi()) {
			delete[] scan;
			return;
		}
	}
	CWiFiConfig *cfg = new CWiFiConfig;
	CNetworkManager::LoadWiFiConfig(cfg);
	m_nWiFi = 0;
	for (unsigned i = 0; i < n; i++) {
		TWiFiRow *r = &m_pWiFi[m_nWiFi++];
		snprintf(r->ssid, sizeof r->ssid, "%s", scan[i].SSID);
		r->rssi = scan[i].nRSSI;
		r->open = scan[i].bOpen;
		r->saved = cfg->Find(r->ssid) >= 0;
		r->seen = true;
		r->other = false;
	}
	delete[] scan;
	for (unsigned i = 0; i < cfg->GetCount(); i++) {          /* saved ones that are not in sight */
		bool seen = false;
		for (int j = 0; j < m_nWiFi; j++) seen |= !strcmp(m_pWiFi[j].ssid, cfg->Get(i)->SSID);
		if (seen) continue;
		TWiFiRow *r = &m_pWiFi[m_nWiFi++];
		snprintf(r->ssid, sizeof r->ssid, "%s", cfg->Get(i)->SSID);
		r->saved = true;
		r->seen = r->open = r->other = false;
	}
	delete cfg;
	m_pWiFi[m_nWiFi++].other = true;
	m_Screen = ScrWiFi;
	m_nSel = m_nTop = 0;
}

void CX16Menu::WiFiConnect(const char *ssid, const char *psk, bool hidden)
{
	CWiFiConfig *cfg = new CWiFiConfig;
	if (!CNetworkManager::LoadWiFiConfig(cfg)) {
		Status("%s", L("wpa_supplicant.conf tiene algo que no entiendo: no lo toco", "wpa_supplicant.conf has something unknown: it stays as it is"));
	} else if (psk ? !cfg->Add(ssid, psk, hidden) : !cfg->MakeFirst(ssid)) {
		Status("%s", psk && psk[0] ? L("La contraseña tiene que tener entre 8 y 63 caracteres", "The password must have 8 to 63 characters")
		                           : L("Ya hay demasiadas redes guardadas: borra una", "Too many saved networks: forget one"));
	} else {
		if (!cfg->GetCountry()[0]) cfg->SetCountry("ES");
		if (CNetworkManager::SaveWiFiConfig(*cfg)) {
			if (m_pSet->net_mode == 0 || m_pSet->net_mode == 3) m_pSet->net_mode = 1;
			m_bNeedReboot = true;
			m_nSel = 0;
			Back();
			Status(L("%s guardada: conecta al reiniciar la Raspberry (Inicio)", "%s saved: connects after restarting the Raspberry (Home)"), ssid);
		} else {
			Status("%s", plat_card_lent() ? L("Quita antes la tarjeta de la Pi como disco del X16", "First eject the Pi's card from the X16")
			                              : L("No se ha podido guardar en la tarjeta", "It could not be saved on the card"));
		}
	}
	delete cfg;
}

void CX16Menu::WiFiForget(const char *ssid)
{
	CWiFiConfig *cfg = new CWiFiConfig;
	if (CNetworkManager::LoadWiFiConfig(cfg) && cfg->Remove(ssid) && CNetworkManager::SaveWiFiConfig(*cfg)) {
		for (int i = 0; i < m_nWiFi; i++) {
			if (!strcmp(m_pWiFi[i].ssid, ssid)) m_pWiFi[i].saved = false;
		}
		Status(L("%s olvidada", "%s forgotten"), ssid);
	}
	delete cfg;
}

void CX16Menu::DrawWiFi(void)
{
	DrawFrame(L("Red WiFi", "WiFi network"));
	if (m_nSel < m_nTop) m_nTop = m_nSel;
	if (m_nSel >= m_nTop + ROWS) m_nTop = m_nSel - ROWS + 1;
	for (int r = 0; r < ROWS && m_nTop + r < m_nWiFi; r++) {
		const TWiFiRow *w = &m_pWiFi[m_nTop + r];
		char v[60];
		if (w->other) {
			DrawRow(r, m_nTop + r == m_nSel, L("Otra (oculta)...", "Another one (hidden)..."), "", C_HI);
			continue;
		}
		if (w->seen) snprintf(v, sizeof v, "%4d dBm  %s%s", w->rssi, w->open ? L("abierta  ", "open  ") : "", w->saved ? L("guardada", "saved") : "");
		else snprintf(v, sizeof v, "%s", w->saved ? L("guardada, no se ve", "saved, out of sight") : "");
		DrawRow(r, m_nTop + r == m_nSel, w->ssid, v, C_FG, 320);
	}
	Footer(L("Enter: conectar   Supr: olvidarla   Esc: volver", "Enter: connect   Del: forget it   Esc: back"),
	       L("Cuanto más cerca de 0, más señal. Solo redes de 2,4 GHz.", "The closer to 0, the stronger. Only 2.4 GHz networks."));
}

/* ---- pads ---------------------------------------------------------------------------- */

static const char *const PAD_BTN[8] = { "B", "Y", "Select", "Start", "A", "X", "L", "R" };

void CX16Menu::StepPadMap(void)
{
	unsigned raw = m_pInput->PadRaw((unsigned) m_nPadSel);
	bool skip = false;
	TNavKey k;
	while ((k = m_pInput->GetNav()) != NavNone) {     /* keyboard only: the pads are captured */
		if (k == NavBack) {
			m_Screen = ScrPage;
		} else if (k == NavDelete) {              /* back to the standard ones */
			for (int i = 0; i < PADMAPS; i++) {
				if (m_pSet->padmap[i].id == m_NewMap.id) m_pSet->padmap[i].id = 0;
			}
			m_Screen = ScrPage;
			Status("%s", L("Botones normales", "Standard buttons"));
		} else if (k == NavEnter) {
			skip = true;
		}
	}
	if (!m_pInput->PadPresent((unsigned) m_nPadSel)) m_Screen = ScrPage;
	if (m_Screen != ScrPadMap) {
		Back();
		return;
	}
	unsigned fresh = raw & ~m_nPadHeld;
	if (m_nPadHeld == ~0u) {                          /* until everything is released */
		if (raw == 0) m_nPadHeld = 0;
	} else if (fresh || skip) {
		unsigned bit = 255;
		for (unsigned b = 0; b < 32 && fresh; b++) {
			if (fresh & (1u << b)) { bit = b; break; }
		}
		m_NewMap.btn[m_nPadStep++] = (unsigned char) bit;
		m_nPadHeld = ~0u;
		m_bDirty = TRUE;
	}
	if (m_nPadStep >= 8) {
		int slot = 0;                             /* its own entry, a free one, or the oldest */
		for (int i = PADMAPS - 1; i >= 0; i--) if (!m_pSet->padmap[i].id) slot = i;
		for (int i = 0; i < PADMAPS; i++) if (m_pSet->padmap[i].id == m_NewMap.id) slot = i;
		m_pSet->padmap[slot] = m_NewMap;
		Back();
		Status("%s", L("Botones guardados: pruébalos en «Probar los mandos»", "Buttons saved: try them in \"Test the pads\""));
	}
}

/* ---- navigation ------------------------------------------------------------------------ */

void CX16Menu::NavList(TNavKey k, int count)
{
	switch (k) {
	case NavUp: m_nSel = m_nSel > 0 ? m_nSel - 1 : count - 1; break;
	case NavDown: m_nSel = m_nSel + 1 < count ? m_nSel + 1 : 0; break;
	case NavPageUp: m_nSel = m_nSel > ROWS ? m_nSel - ROWS : 0; break;
	case NavPageDown: m_nSel = m_nSel + ROWS < count ? m_nSel + ROWS : (count ? count - 1 : 0); break;
	default: break;
	}
	if (m_nSel < 0) m_nSel = 0;
}

void CX16Menu::NavPage(TNavKey k)
{
	const TRow *r = &m_Rows[m_nSel < m_nRows ? m_nSel : 0];
	switch (k) {
	case NavUp: case NavDown: {
		int n = m_nSel;
		do {                                      /* information rows are not selectable */
			n = (n + (k == NavUp ? m_nRows - 1 : 1)) % m_nRows;
		} while (m_Rows[n].kind == KInfo && n != m_nSel);
		m_nSel = n;
		break;
	}
	case NavLeft: case NavRight:
		if (r->kind == KValue) {
			Change(r->id, k == NavLeft ? -1 : 1);
		} else {
			GoPage(m_Page + (k == NavLeft ? -1 : 1));
		}
		break;
	case NavPrevTab: case NavPageUp: GoPage(m_Page - 1); break;
	case NavNextTab: case NavPageDown: GoPage(m_Page + 1); break;
	case NavEnter:
		m_Status[0] = 0;
		if (r->kind == KValue) Change(r->id, 0);
		else if (r->kind == KAction) Activate(r->id);
		break;
	case NavBack: Close(); break;
	default: break;
	}
}

boolean CX16Menu::Step(void)
{
	if (!m_bOpen) {
		return FALSE;
	}
	if (m_Screen == ScrText) {
		StepText();
	} else if (m_Screen == ScrPadMap) {
		StepPadMap();
	} else if (m_Screen == ScrPadTest) {
		TNavKey k;
		while ((k = m_pInput->GetNav()) != NavNone) {
			if (k == NavBack) {
				Back();
				break;
			}
		}
		m_bDirty = TRUE;                          /* live */
	}
	TNavKey k;
	while (m_bOpen && m_Screen != ScrText && m_Screen != ScrPadMap && m_Screen != ScrPadTest && (k = m_pInput->GetNav()) != NavNone) {
		m_bDirty = TRUE;
		if (m_Screen == ScrPage) {
			NavPage(k);
		} else if (m_Screen == ScrBrowse) {
			if (k == NavBack) Back();
			else if (k == NavLeft) GoUp();
			else if (k == NavEnter || k == NavRight) ActivateBrowse();
			else NavList(k, m_nEntries);
		} else if (m_Screen == ScrWiFi) {
			const TWiFiRow *w = &m_pWiFi[m_nSel];
			if (k == NavBack) {
				Back();
			} else if (k == NavDelete && w->saved) {
				WiFiForget(w->ssid);
			} else if (k == NavEnter && w->other) {
				AskText(L("Nombre de la red", "Name of the network"), "", WIFI_SSID_MAX, T_SSID);
			} else if (k == NavEnter && (w->saved || w->open)) {
				WiFiConnect(w->ssid, w->saved ? 0 : "", false);
			} else if (k == NavEnter) {
				char title[80];
				snprintf(title, sizeof title, L("Contraseña de %s", "Password of %s"), w->ssid);
				snprintf(m_WiFiSSID, sizeof m_WiFiSSID, "%s", w->ssid);
				m_bWiFiHidden = false;
				AskText(title, "", WIFI_PSK_MAX, T_PSK);
			} else {
				NavList(k, m_nWiFi);
			}
		} else if (m_Screen == ScrAbout) {
			if (k == NavBack || k == NavEnter) Back();
			else if (k == NavUp) m_nTop--;
			else if (k == NavDown) m_nTop++;
			else if (k == NavLeft || k == NavPageUp || k == NavPrevTab) m_nTop -= ROWS;
			else if (k == NavRight || k == NavPageDown || k == NavNextTab) m_nTop += ROWS;
			if (m_nTop > ABOUT_LINES - ROWS) m_nTop = ABOUT_LINES - ROWS;
			if (m_nTop < 0) m_nTop = 0;
		} else if (m_Screen == ScrDate) {
			static const int LO[5] = { 1, 1, 24, 0, 0 }, HI[5] = { 31, 12, 99, 23, 59 };
			if (k == NavBack) Back();
			else if (k == NavLeft) m_nSel = (m_nSel + 4) % 5;
			else if (k == NavRight) m_nSel = (m_nSel + 1) % 5;
			else if (k == NavUp) m_Date[m_nSel] = cycle(m_Date[m_nSel], 1, LO[m_nSel], HI[m_nSel]);
			else if (k == NavDown) m_Date[m_nSel] = cycle(m_Date[m_nSel], -1, LO[m_nSel], HI[m_nSel]);
			else if (k == NavEnter) {
				HostTimeSetLocal(2000 + m_Date[2], m_Date[1], m_Date[0], m_Date[3], m_Date[4]);
				uint8_t d[7];
				HostTimeGet(d);
				machine_set_rtc(d);
				Back();
				Status("%s", L("Hora puesta (la verá el X16 al salir)", "Time set (the X16 gets it on leaving)"));
			}
		}
	}
	if (!m_bOpen) {
		return m_bReboot;
	}
	unsigned now = CTimer::Get()->GetTicks();
	if (now - m_nLastTick >= 100 && m_Screen == ScrPage) {    /* once a second: the live figures */
		m_bDirty = TRUE;
	}
	if (m_bDirty) {
		m_nLastTick = now;
		m_bDirty = FALSE;
		Draw();
	}
	return m_bReboot;
}

/* ---- drawing ------------------------------------------------------------------------------- */

void CX16Menu::DrawFrame(const char *title)
{
	CX16Display *d = m_pDisplay;
	d->Clear(C_BG);
	d->FillRect(0, 0, CX16Display::W, 36, C_TITLE);
	d->Text(12, 2, "Commander X16", C_HI, C_TITLE, 2);
	d->Text(CX16Display::W - 12 - d->TextWidth(title), 10, title, C_FG, C_TITLE);
}

void CX16Menu::DrawRow(int r, bool sel, const char *label, const char *value, u32 colour, int valueX)
{
	int y = 68 + r * 19;
	u32 bg = sel ? C_SEL : C_BG;
	if (sel) m_pDisplay->FillRect(8, y, 624, 18, bg);
	m_pDisplay->Text(16, y + 1, label, colour, bg);
	if (value[0]) m_pDisplay->Text(valueX, y + 1, value, sel ? 0xFFFFFFFF : C_HI, bg);
}

void CX16Menu::Footer(const char *keys, const char *help)
{
	m_pDisplay->FillRect(8, 418, 624, 1, C_TITLE);
	m_pDisplay->Text(12, 424, help, C_FG, C_BG);
	if (m_Status[0]) m_pDisplay->Text(12, 442, m_Status, C_OK, C_BG);
	m_pDisplay->Text(12, 460, keys, C_DIM, C_BG);
}

void CX16Menu::DrawPage(void)
{
	static const char *const TABS_ES[PgCount] = { "Inicio", "Discos", "Máquina", "Imagen", "Mandos", "Red", "Tarjetas", "Sistema" };
	static const char *const TABS_EN[PgCount] = { "Home", "Disks", "Machine", "Picture", "Pads", "Network", "Cards", "System" };
	BuildPage();
	if (m_nSel >= m_nRows || m_Rows[m_nSel].kind == KInfo) m_nSel = 0;
	DrawFrame(m_Page == PgHome ? Info.version : "x16metal");
	int x = 8;
	for (int i = 0; i < PgCount; i++) {
		const char *t = L(TABS_ES[i], TABS_EN[i]);
		int w = m_pDisplay->TextWidth(t) + 16;
		u32 bg = i == m_Page ? C_SEL : C_BG;
		m_pDisplay->FillRect(x, 40, w, 20, bg);
		m_pDisplay->Text(x + 8, 42, t, i == m_Page ? 0xFFFFFFFF : C_DIM, bg);
		x += w + 2;
	}
	for (int i = 0; i < m_nRows; i++) {
		const TRow *r = &m_Rows[i];
		char v[96];
		if (r->kind == KValue && i == m_nSel) snprintf(v, sizeof v, "< %s >", r->value);
		else snprintf(v, sizeof v, "%s", r->value);
		DrawRow(i, i == m_nSel, r->label, v, r->kind == KInfo ? C_DIM : C_FG, r->label[0] ? 296 : 16);
	}
	Footer(L("Flechas: mover y cambiar   Enter: elegir   Tab: otra página   Esc: volver",
	         "Arrows: move and change   Enter: choose   Tab: next page   Esc: back"),
	       m_Rows[m_nSel].help);
}

void CX16Menu::Draw(void)
{
	switch (m_Screen) {
	case ScrPage: DrawPage(); break;
	case ScrBrowse: DrawBrowser(); break;
	case ScrText: DrawText(); break;
	case ScrPadTest: DrawPadTest(); break;
	case ScrPadMap: DrawPadMap(); break;
	case ScrDate: DrawDate(); break;
	case ScrAbout: DrawAbout(); break;
	case ScrWiFi: DrawWiFi(); break;
	}
	m_pDisplay->Present();
}

void CX16Menu::DrawAbout(void)
{
	DrawFrame(L("Acerca de x16metal", "About x16metal"));
	char t[80];
	snprintf(t, sizeof t, "x16metal %s", Info.version ? Info.version : "");
	m_pDisplay->Text(16, 44, t, C_DIM, C_BG);
	snprintf(t, sizeof t, "%d-%d / %d", m_nTop + 1, m_nTop + ROWS, (int) ABOUT_LINES);
	m_pDisplay->Text(CX16Display::W - 16 - m_pDisplay->TextWidth(t), 44, t, C_DIM, C_BG);
	for (int r = 0; r < ROWS && m_nTop + r < ABOUT_LINES; r++) {
		const char *l = L(ABOUT_ES[m_nTop + r], ABOUT_EN[m_nTop + r]);
		bool heading = l[0] == '#';
		m_pDisplay->Text(16, 69 + r * 19, l + heading, heading ? C_HI : C_FG, C_BG);
	}
	Footer(L("Arriba y abajo: mover   Izquierda y derecha: página   Esc: volver",
	         "Up and down: move   Left and right: page   Esc: back"), "");
}

void CX16Menu::DrawBrowser(void)
{
	static const char *const T_ES[] = { "Elegir disco (.img)", "Cargar un programa (.prg)", "Elegir cartucho (.crt)", "Elegir sonidos MIDI (.sf2)" };
	static const char *const T_EN[] = { "Choose disk (.img)", "Load a program (.prg)", "Choose cartridge (.crt)", "Choose MIDI sounds (.sf2)" };
	DrawFrame(L(T_ES[m_Browse], T_EN[m_Browse]));
	m_pDisplay->Text(16, 44, m_Dir, C_DIM, C_BG);
	if (m_nSel < m_nTop) m_nTop = m_nSel;
	if (m_nSel >= m_nTop + ROWS) m_nTop = m_nSel - ROWS + 1;
	for (int r = 0; r < ROWS && m_nTop + r < m_nEntries; r++) {
		const TEntry *e = &m_pEntries[m_nTop + r];
		char name[140], size[24] = "";
		snprintf(name, sizeof name, e->dir ? "[%.60s]" : "%.62s", e->name);
		if (!e->dir) {
			if (e->size >= 10u << 20) snprintf(size, sizeof size, "%8llu MB", e->size >> 20);
			else snprintf(size, sizeof size, "%8llu KB", (e->size + 1023) >> 10);
		}
		if (e->special) {
			size[0] = 0;
			snprintf(name, sizeof name, ">> %s", e->name);
		}
		DrawRow(r, m_nTop + r == m_nSel, name, size, e->special ? C_OK : e->dir ? C_HI : C_FG, 536);
	}
	if (m_nEntries == 0 || (m_nEntries == 1 && m_pEntries[0].dir)) {
		m_pDisplay->Text(16, 110, L("(aquí no hay ficheros de este tipo)", "(no files of this kind here)"), C_DIM, C_BG);
	}
	char pos[32];
	snprintf(pos, sizeof pos, "%d / %d", m_nEntries ? m_nSel + 1 : 0, m_nEntries);
	m_pDisplay->Text(CX16Display::W - 16 - m_pDisplay->TextWidth(pos), 44, pos, C_DIM, C_BG);
	Footer(L("Enter: elegir   Izquierda: carpeta de arriba   Esc: volver", "Enter: choose   Left: parent folder   Esc: back"),
	       m_nEntries && m_pEntries[m_nSel].special ? L("El X16 usa los ficheros de esta tarjeta, menos los de arranque de la Pi.",
	                                                    "The X16 uses the files of this card, but not those that start the Pi.") : "");
}

void CX16Menu::DrawText(void)
{
	DrawFrame(m_TextTitle);
	m_pDisplay->FillRect(12, 116, 616, 26, C_TITLE);
	char line[210];
	size_t n = strlen(m_Text);
	snprintf(line, sizeof line, "%s_", n > 74 ? m_Text + n - 74 : m_Text);
	m_pDisplay->Text(18, 121, line, 0xFFFFFFFF, C_TITLE);
	Footer(L("Enter: aceptar   Esc: dejarlo como estaba", "Enter: accept   Esc: leave it as it was"), "");
	snprintf(line, sizeof line, L("Teclado: %s (se cambia en la página Máquina)", "Keyboard: %s (changed on the Machine page)"), g_keymaps[m_pSet->keymap]);
	m_pDisplay->Text(16, 160, line, C_DIM, C_BG);
}

void CX16Menu::DrawPadTest(void)
{
	static const struct { unsigned bit; const char *name; } B[12] = {
		{ JOY_BTN_UP, "Up" }, { JOY_BTN_DOWN, "Down" }, { JOY_BTN_LEFT, "Left" }, { JOY_BTN_RIGHT, "Right" },
		{ JOY_BTN_A, "A" }, { JOY_BTN_B, "B" }, { JOY_BTN_X, "X" }, { JOY_BTN_Y, "Y" },
		{ JOY_BTN_L, "L" }, { JOY_BTN_R, "R" }, { JOY_BTN_SELECT, "Select" }, { JOY_BTN_START, "Start" } };
	DrawFrame(L("Probar los mandos", "Test the pads"));
	for (int p = 0; p < CX16Input::PADS; p++) {
		int y = 56 + p * 86;
		char line[96];
		bool on = m_pInput->PadPresent((unsigned) p);
		if (on) {
			snprintf(line, sizeof line, L("Mando %d (USB %04X:%04X), puerto %d del X16   botones: %08X", "Pad %d (USB %04X:%04X), X16 port %d   buttons: %08X"), p + 1,
			         m_pInput->PadId((unsigned) p) >> 16, m_pInput->PadId((unsigned) p) & 0xFFFF, m_pSet->pad_port[p], m_pInput->PadRaw((unsigned) p));
		} else {
			snprintf(line, sizeof line, L("Mando %d: no conectado", "Pad %d: not connected"), p + 1);
		}
		m_pDisplay->Text(16, y, line, on ? C_FG : C_DIM, C_BG);
		for (int i = 0, x = 16; on && i < 12; i++) {
			bool down = m_pInput->PadX16((unsigned) p) & B[i].bit;
			int w = m_pDisplay->TextWidth(B[i].name) + 14;
			u32 bg = down ? 0xFF20A050 : C_TITLE;
			m_pDisplay->FillRect(x, y + 22, w, 24, bg);
			m_pDisplay->Text(x + 7, y + 26, B[i].name, down ? 0xFFFFFFFF : C_DIM, bg);
			x += w + 4;
		}
	}
	Footer(L("Esc (en el teclado) o Start+Select: salir", "Esc (on the keyboard) or Start+Select: leave"), "");
}

void CX16Menu::DrawPadMap(void)
{
	char t[60];
	snprintf(t, sizeof t, L("Botones del mando %d", "Buttons of pad %d"), m_nPadSel + 1);
	DrawFrame(t);
	for (int i = 0; i < 8; i++) {
		char v[40] = "";
		if (i < m_nPadStep) {
			if (m_NewMap.btn[i] < 32) snprintf(v, sizeof v, L("botón %d", "button %d"), m_NewMap.btn[i] + 1);
			else strcpy(v, "-");
		} else if (i == m_nPadStep) {
			snprintf(v, sizeof v, "%s", L("púlsalo en el mando", "press it on the pad"));
		}
		DrawRow(i + 1, i == m_nPadStep, PAD_BTN[i], v, i <= m_nPadStep ? C_FG : C_DIM, 160);
	}
	Footer(L("Enter: saltar este   Supr: volver a los normales   Esc: dejarlo", "Enter: skip this one   Del: back to standard   Esc: leave it"),
	       L("Los nombres son los del mando del X16 (como el de la Super Nintendo).", "The names are those of the X16's pad (like a Super Nintendo one)."));
}

void CX16Menu::DrawDate(void)
{
	DrawFrame(L("Fecha y hora del X16", "Date and time of the X16"));
	static const int X[5] = { 60, 140, 220, 380, 460 };
	static const char *const N_ES[5] = { "día", "mes", "año", "hora", "minuto" }, *const N_EN[5] = { "day", "month", "year", "hour", "minute" };
	for (int i = 0; i < 5; i++) {
		char v[8];
		snprintf(v, sizeof v, i == 2 ? "20%02d" : "%02d", m_Date[i]);
		u32 bg = i == m_nSel ? C_SEL : C_BG;
		m_pDisplay->Text(X[i], 120, L(N_ES[i], N_EN[i]), C_DIM, C_BG);
		m_pDisplay->FillRect(X[i] - 4, 140, m_pDisplay->TextWidth(v, 2) + 8, 36, bg);
		m_pDisplay->Text(X[i], 142, v, 0xFFFFFFFF, bg, 2);
	}
	Footer(L("Izq., dcha.: campo   Arriba, abajo: cambiar   Enter: ponerla   Esc: dejarlo",
	         "Left, right: field   Up, down: change   Enter: set it   Esc: leave it"), "");
}
