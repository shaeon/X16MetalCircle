/*
 * menu.cpp - the menu, drawn in RAM and shown on a frame buffer page of its own (core 0).
 *
 * The emulated machine is paused while the menu is open.  Each page is rebuilt from the
 * settings whenever it is drawn (BuildPage); Change() and Activate() do the work.  File
 * choices call machine_request_disk() / machine_request_prg(); both run their SD card
 * work on this core (see machine.c).
 *
 * License: GPL-3.0-or-later (part of X16MetalCircle)
 */
#include "menu.h"
#include "exclusions.h"
#include "version.h"
#include "update/update.h"
#include "about.h"
#include "lang.h"
#include <stdio.h>
#include "hdmi_aspect.h"
#include "hosttime.h"
#include "net/network.h"
#include "midiio.h"
#include "net/modem.h"
#include <circle/machineinfo.h>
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

int g_lang = 1;

static const u32 C_BG = 0xFF101830, C_FG = 0xFFE0E0E0, C_SEL = 0xFF3060C0, C_HI = 0xFFFFD040,
                 C_DIM = 0xFF90A0B0, C_OFF = 0xFF546074, C_TITLE = 0xFF204080, C_OK = 0xFF60E080, C_WARN = 0xFFFF8060;

enum { T_WEBPASS, T_HOSTNAME, T_SSID, T_PSK };  /* what a text is asked for */

enum {                                    /* rows */
	R_RESUME = 1, R_DISK, R_PRG, R_RESET, R_REBOOT,
	R_EJECT, R_CART, R_CART_EJECT, R_FAST, R_RUN, R_CACHE,
	R_RAM, R_CPU, R_KEYMAP, R_MIDLINE, R_YMIRQ,
	R_ASPECT, R_SCAN, R_SYNC, R_AUDIO, R_VOLUME,
	R_PORT1, R_PORT2, R_PORT3, R_PORT4, R_PADTEST, R_MAP1, R_MAP2, R_MAP3, R_MAP4,
	R_NETMODE, R_WIFI, R_TIMENET, R_DATE, R_TZ, R_DST, R_WEB, R_WEBPASS, R_HOSTNAME,
	R_MIDI, R_MIDIOUT, R_SF2, R_MIDIVOL, R_SERIAL,
	R_LANG, R_CLOCK, R_THERM, R_LOG, R_ABOUT, R_POWEROFF,
	R_HDMI, R_SHARP, R_INTSCALE, R_PROTECT, R_WEBCONFIG, R_WEBEDIT, R_WEBLOG, R_TCPWIN,
	R_UPDATE, R_UPDPKG, R_UPDBOOT, R_K400
};

CX16Menu::CX16Menu(CX16Display *d, CX16Input *i, TSettings *s, const char *cfg)
:	m_pDisplay(d), m_pInput(i), m_pSet(s), m_pCfg(cfg),
	m_bOpen(FALSE), m_bDirty(FALSE), m_bReboot(FALSE), m_bNeedReset(false), m_bNeedReboot(false), m_Boot(*s), m_Saved(*s), m_nLastNav(0), m_bMarked(false),
	m_Screen(ScrPage), m_Page(PgHome), m_bTabs(true), m_bPowerOff(false), m_bReverted(false), m_nOldMode(0), m_nOldInt(0), m_nConfirmLeft(0), m_nConfirmStart(0), m_nSel(0), m_nTop(0), m_nLastTick(0), m_nRows(0),
	m_Browse(BrowseImage), m_pEntries(0), m_nEntries(0), m_nTextMax(0), m_nTextFor(0), m_TextBack(ScrPage),
	m_nPadSel(0), m_nPadStep(0), m_nPadHeld(0), m_UpdStep(UpdRun), m_nUpdList(0), m_nUpdDone(0), m_pWiFi(0), m_nWiFi(0)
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
	m_nSel = m_PageSel[m_Page];               /* where it was closed; the first time, on the names of the pages */
	GoPage(m_Page);
}

void CX16Menu::Close(void)
{
	Save();
	if (m_Screen == ScrPage) m_PageSel[m_Page] = m_nSel;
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

#define LEN(a) ((int) (sizeof a / sizeof a[0]))

/* the options that only count from the next start of the Pi */
static const int REBOOT[] = { R_CACHE, R_HDMI, R_SHARP, R_INTSCALE, R_AUDIO, R_NETMODE, R_TIMENET, R_TCPWIN, R_WEB, R_MIDIOUT };

bool CX16Menu::Pending(int id) const
{
	const TSettings *s = m_pSet, *b = &m_Boot;
	switch (id) {
	case R_CACHE: return s->cache_mb != b->cache_mb;
	case R_HDMI: return s->hdmi_mode != b->hdmi_mode;
	case R_SHARP: return RASPPI < 5 && s->hdmi_mode && s->sharp != b->sharp;        /* (on the Pi 5, at once) */
	case R_INTSCALE: return RASPPI < 5 && s->hdmi_mode && s->int_scale != b->int_scale;
	case R_AUDIO: return s->hdmi_audio != b->hdmi_audio;
	case R_NETMODE: return s->net_mode != b->net_mode;
	case R_TIMENET: return s->time_net != b->time_net;
	case R_TCPWIN: return s->tcp_win != b->tcp_win;
	case R_WEB: return !s->web != !b->web;
	case R_MIDIOUT: return (s->midi_out == MIDI_TO_GPIO14) != (b->midi_out == MIDI_TO_GPIO14);
	}
	return false;
}

bool CX16Menu::NeedsReboot(void) const
{
	bool need = m_bNeedReboot;
	for (int i = 0; i < LEN(REBOOT); i++) need |= Pending(REBOOT[i]);
	return need;
}

/* Done with every save, not only on restarting from the menu: the Pi may also be switched off
 * and on again. */
void CX16Menu::MarkDisplay(void)
{
	if (m_bReverted || plat_card_lent() || m_Screen == ScrConfirm) return;
	if (Pending(R_HDMI) || Pending(R_INTSCALE)) {
		THdmiMark m = { m_Boot.hdmi_mode, 0, m_Boot.int_scale };
		HdmiMarkWrite(&m);
		m_bMarked = true;
	} else if (m_bMarked) {                   /* changed back */
		remove(HDMI_MARK);
		m_bMarked = false;
	}
}

void CX16Menu::Save(void)
{
	m_Saved = *m_pSet;
	MarkDisplay();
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
	if (kind == KInfo && m_nRows && Selectable(m_nRows - 1) && m_nRows < MAX_ROWS) {
		m_Rows[m_nRows] = m_Rows[m_nRows - 1];          /* a line between what can be chosen and what is only told */
		m_Rows[m_nRows++].kind = KSep;
	}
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

void CX16Menu::Off(int id, const char *label, const char *value)
{
	if (m_nRows >= MAX_ROWS) return;
	TRow *r = &m_Rows[m_nRows++];
	r->id = id;
	r->kind = KOff;
	r->help = "";
	snprintf(r->label, sizeof r->label, "%s", label);
	snprintf(r->value, sizeof r->value, "%s", value);
}

static const char *base_name(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

/* the same limits as in ZXMetalCircle */
static const char *signal_name(int rssi) { return rssi > -60 ? L("buena", "good") : rssi >= -70 ? L("regular", "fair") : L("mala", "poor"); }
static u32 signal_colour(int rssi) { return rssi > -60 ? C_OK : rssi >= -70 ? C_HI : C_WARN; }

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
		       NeedsReboot() ? L("hace falta para aplicar cambios", "needed to apply changes") : "");
		if (CUpdate::Get()->GetFound()[0]) {
			Action(R_UPDATE, L("Actualizar...", "Update..."), L("Baja la versión nueva de GitHub y la instala.", "Downloads the new version from GitHub and installs it."), L("a la %s", "to %s"), CUpdate::Get()->GetFound());
		}
		if (m_bNeedReset) Info_("", "%s", L("Al salir, el X16 se reiniciará para aplicar los cambios.", "On leaving, the X16 resets to apply the changes."));
		if (machine_cart_info(buf, 33)) Info_(L("Cartucho", "Cartridge"), "%s", buf);
		if (CUpdate::Get()->GetFound()[0]) {
			snprintf(buf, sizeof buf, L("%s (hay una nueva: %s)", "%s (there is a new one: %s)"), Info.version, CUpdate::Get()->GetFound());
			Info_(L("Versión", "Version"), "%s", buf);
		} else {
			Info_(L("Versión", "Version"), "%s", Info.version ? Info.version : "");
		}
		Info_(L("Modelo", "Model"), "%s", CMachineInfo::Get()->GetMachineName());
		if (CNetworkManager::Get()->IsRunning()) Info_(L("Red", "Network"), "%s", CNetworkManager::Get()->GetStateText());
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
		Action(R_CART, L("Cartucho (.crt, .bin)...", "Cartridge (.crt, .bin)..."), L("Se mete al reiniciar el X16 y se queda puesto.", "Goes in with a reset of the X16 and stays there."), "%s",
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
		OptionName(R_K400, s->k400_fn, buf, sizeof buf);
		Value(R_K400, L("Teclas F del Logitech K400 Plus", "F keys of the Logitech K400 Plus"), L("Sin Fn, F12 abre el menú directamente. Solo para ese teclado.", "Without Fn, F12 opens the menu directly. Only for that keyboard."), "%s", buf);
		Value(R_MIDLINE, L("Efectos a mitad de línea", "Effects in mid-line"), L("Para demos que cambian colores dentro de una línea. Gasta más.", "For demos that change colours inside a line. Costs more."), "%s", on_off(s->midline));
		Value(R_YMIRQ, L("Interrupción del YM2151", "YM2151 interrupt"), L("Pocos programas la usan. Gasta más.", "Few programs use it. Costs more."), "%s", on_off(s->ym_irq));
		break;

	case PgPicture:
		Value(R_HDMI, L("Modo HDMI", "HDMI mode"), L("A 60 Hz. Al reiniciar la Raspberry; si no se ve, vuelve solo el de antes.", "At 60 Hz. After restarting; if there is no picture, the old one comes back."), "%s", L(g_hdmi_modes[s->hdmi_mode].es, g_hdmi_modes[s->hdmi_mode].en));
#if RASPPI >= 5
		OptionName(R_SHARP, s->sharp, buf, sizeof buf);
		Value(R_SHARP, L("Nitidez", "Sharpness"), L("Cómo amplía la Pi la imagen.", "How the Pi enlarges the picture."), "%s", buf);
		Value(R_INTSCALE, L("Píxeles iguales", "Equal pixels"), L("Amplía un número entero de veces, con un marco negro.", "Enlarges a whole number of times, with a black frame."), "%s", on_off(s->int_scale));
		if (s->int_scale) Off(R_ASPECT, L("Formato de la imagen", "Aspect of the picture"), L("(con píxeles iguales, 4:3)", "(with equal pixels, 4:3)"));
		else Value(R_ASPECT, L("Formato de la imagen", "Aspect of the picture"), L("En 16:9 estira la imagen a toda la pantalla.", "16:9 stretches the picture to the whole display."), "%s", s->video_mode ? "16:9" : "4:3");
#else
		if (s->hdmi_mode == 0) {
			Off(R_SHARP, L("Nitidez", "Sharpness"), L("(en 640x480 amplía la pantalla)", "(at 640x480 the display enlarges)"));
			Off(R_INTSCALE, L("Píxeles iguales", "Equal pixels"), "");
		} else {
			OptionName(R_SHARP, s->sharp, buf, sizeof buf);
			Value(R_SHARP, L("Nitidez", "Sharpness"), L("Cómo amplía la Pi la imagen. Al reiniciar la Raspberry.", "How the Pi enlarges the picture. After restarting the Raspberry."), "%s", buf);
			Value(R_INTSCALE, L("Píxeles iguales", "Equal pixels"), L("Amplía un número entero de veces, con un marco negro. Al reiniciar.", "Enlarges a whole number of times, with a black frame. After restarting."), "%s", on_off(s->int_scale));
		}
		if (Info.boot_mode) Off(R_ASPECT, L("Formato de la imagen", "Aspect of the picture"), L("(solo en 640x480)", "(only at 640x480)"));
		else Value(R_ASPECT, L("Formato de la imagen", "Aspect of the picture"), L("Lo que se le dice al televisor. En 16:9 estira la imagen.", "What the display is told. 16:9 stretches the picture."), "%s", s->video_mode ? "16:9" : "4:3");
#endif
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
		Action(R_WIFI, L("Elegir red WiFi...", "Choose WiFi network..."), L("Busca las redes y guarda la contraseña en la tarjeta. Hace falta un teclado.", "Looks for networks and saves the password on the card. Needs a keyboard."));
		Action(R_HOSTNAME, L("Nombre en la red...", "Name in the network..."), L("La página responde también en http://nombre.local/", "The page also answers at http://name.local/"), "%s", s->hostname);
		Value(R_TIMENET, L("Hora por internet", "Time from the internet"), L("Pone el reloj del X16 al conectar. Al reiniciar.", "Sets the X16's clock when connected. After restarting."), "%s", on_off(s->time_net));
		Value(R_TZ, L("Zona horaria", "Time zone"), L("Diferencia con la hora universal, sin contar el horario de verano.", "Difference to universal time, without summer time."), "UTC%c%d:%02d", s->tz < 0 ? '-' : '+', abs(s->tz) / 60, abs(s->tz) % 60);
		Value(R_DST, L("Horario de verano", "Summer time"), L("Las fechas del cambio.", "The dates of the change."), "%s", L(D_ES[s->dst], D_EN[s->dst]));
		Value(R_WEB, L("Página web", "Web page"), L("Para pasar ficheros desde el ordenador o el móvil. Al reiniciar.", "To move files from a computer or phone. After restarting."), "%s",
		      s->web == 0 ? L("no", "off") : s->web == 1 ? L("sí", "on") : L("solo leer", "read only"));
		Action(R_WEBPASS, L("Contraseña de la web...", "Password of the web page..."), L("Vacía: entra cualquiera que esté en tu red.", "Empty: anyone in your network can enter."), "%s", s->web_password[0] ? "********" : L("(sin contraseña)", "(no password)"));
		if (s->web) {
			Value(R_PROTECT, L("Ficheros del sistema", "System files"), L("Que desde la web no se puedan tocar los que necesita la Pi.", "Whether the web page can touch the files that the Pi needs."), "%s", s->web_protect ? L("protegidos", "protected") : L("sin proteger", "not protected"));
			Value(R_WEBCONFIG, L("Configuración por web", "Settings by web"), L("Cambiar estos ajustes, y reiniciar o apagar la Pi, desde la web.", "Change these settings, and restart or turn off the Pi, from the web page."), "%s", on_off(s->web_config));
			Value(R_WEBEDIT, L("Editar textos por web", "Edit texts by web"), L("Los .txt, .cfg, .bas... de la tarjeta.", "The .txt, .cfg, .bas... of the card."), "%s", on_off(s->web_edit));
			Value(R_WEBLOG, L("Registro por web", "Log by web"), L("Lo que va apuntando el emulador, y medir la velocidad de la red.", "What the emulator writes down, and a speed test of the network."), "%s", on_off(s->web_log));
		}
		OptionName(R_TCPWIN, OptionGet(R_TCPWIN), buf, sizeof buf) || snprintf(buf, sizeof buf, "%d", s->tcp_win);
		Value(R_TCPWIN, L("Ventana de TCP", "TCP window"), L("Una mayor puede acelerar las subidas por la web. Al reiniciar.", "A bigger one can make uploads to the web page faster. After restarting."), "%s", buf);
		Info_(L("Estado", "State"), "%s", net ? net->GetStateText() : "");
		int rssi = CNetworkManager::Get()->GetSignal();
		if (rssi < 0) Info_(L("Señal", "Signal"), "%s (%d dBm)", signal_name(rssi), rssi);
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
		}
		if (s->ser_addr) snprintf(buf, sizeof buf, L("en $%04X", "at $%04X"), s->ser_addr);
		else snprintf(buf, sizeof buf, "%s", L("no", "off"));
		Value(R_SERIAL, L("Tarjeta serie y de red", "Serial and network card"), L("La de TexElec: módem (órdenes AT) y puerto serie. $9FE0 es la habitual.", "TexElec's: modem (AT commands) and serial port. $9FE0 is the usual one."), "%s", buf);
		if (s->midi_addr) {
			if (CMIDIIO::Get()->HasUSB()) Info_("MIDI USB", "%s", L("conectado", "connected"));
		}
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
		if (CUpdate::Get()->GetFound()[0]) Action(R_UPDATE, L("Actualizar...", "Update..."), L("Baja la versión nueva de GitHub y la instala.", "Downloads the new version from GitHub and installs it."), L("a la %s", "to %s"), CUpdate::Get()->GetFound());
		else Action(R_UPDATE, L("Buscar actualización...", "Look for updates..."), L("Pregunta a GitHub si hay una versión nueva.", "Asks GitHub whether there is a new version."));
		Value(R_UPDBOOT, L("Buscar al arrancar", "Look when starting"), L("Cuando haya red. Si hay una versión nueva, sale en Inicio.", "Once there is a network. A new version is shown in Home."), "%s", on_off(s->upd_boot));
		Action(R_UPDPKG, L("Paquete guardado...", "Kept package..."), L("Para volver a la versión de antes: están en la carpeta update.", "To go back to the version before: they are in the update folder."));
		Action(R_POWEROFF, L("Apagar la Raspberry...", "Turn off the Raspberry..."), L("Guarda lo pendiente y cierra la tarjeta. Después se puede desenchufar.", "Saves everything and closes the card. Then it can be unplugged."));
		Action(R_ABOUT, L("Acerca de X16MetalCircle...", "About X16MetalCircle..."), L("Quién lo ha hecho, agradecimientos y licencia.", "Who made it, thanks and licence."));
		Info_(L("Versión", "Version"), "%s", Info.version ? Info.version : "");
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
	if (!Selectable(m_nSel)) m_nSel = FirstRow();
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

/* the expansion slots are $9F60-$9FAF and $9FC0-$9FFF ($9FB0 is the emulator's); 0 = no card */
void CX16Menu::Cards(void)
{
	midicard_configure((unsigned) m_pSet->midi_addr, m_pSet->midi_out, (unsigned) m_pSet->midi_volume);
	serialcard_configure((unsigned) m_pSet->ser_addr);
	m_bNeedReset = true;
}

/* ---- options ------------------------------------------------------------------------------
 * Every setting with a value is a list: the menu goes through it, the web page shows it. */

static const int CACHE[] = { 64, 128, 256, 512 }, RAMBANKS[] = { 64, 128, 256 }, THERM[] = { 0, 65, 70, 75, 80 };
static const int SLOTS[] = { 0, 0x9f60, 0x9f70, 0x9f80, 0x9f90, 0x9fa0, 0x9fc0, 0x9fd0, 0x9fe0, 0x9ff0 };
static const int TCPWIN[] = { 10, 20, 30, 44 };
static int find(const int *a, int n, int v)
{
	for (int i = 0; i < n; i++) if (a[i] == v) return i;
	return -1;
}

int CX16Menu::OptionCount(int id) const
{
	switch (id) {
	case R_CACHE: return LEN(CACHE);
	case R_RAM: return LEN(RAMBANKS);
	case R_KEYMAP: return 28;
	case R_HDMI: return HDMI_MODES;
	case R_SHARP: case R_SCAN: case R_WEB: case R_MIDIOUT: case R_CLOCK: return 3;
	case R_VOLUME: case R_MIDIVOL: return 21;
	case R_PORT1: case R_PORT2: case R_PORT3: case R_PORT4: return 5;
	case R_NETMODE: case R_DST: return 4;
	case R_TZ: return 53;
	case R_MIDI: case R_SERIAL: return LEN(SLOTS);
	case R_THERM: return LEN(THERM);
	case R_TCPWIN: return LEN(TCPWIN);
	default: return 2;
	}
}

int CX16Menu::OptionGet(int id) const
{
	const TSettings *s = m_pSet;
	switch (id) {
	case R_FAST: return s->fast_load;
	case R_RUN: return s->run_prg;
	case R_CACHE: return find(CACHE, LEN(CACHE), s->cache_mb);
	case R_RAM: return find(RAMBANKS, LEN(RAMBANKS), s->ram_banks);
	case R_CPU: return s->cpu816;
	case R_KEYMAP: return s->keymap;
	case R_K400: return s->k400_fn;
	case R_MIDLINE: return s->midline;
	case R_YMIRQ: return s->ym_irq;
	case R_HDMI: return s->hdmi_mode;
	case R_SHARP: return s->sharp;
	case R_INTSCALE: return s->int_scale;
	case R_ASPECT: return s->video_mode;
	case R_SCAN: return s->scanlines;
	case R_SYNC: return !s->sync_video;
	case R_AUDIO: return s->hdmi_audio;
	case R_VOLUME: return s->volume / 5;
	case R_PORT1: case R_PORT2: case R_PORT3: case R_PORT4: return s->pad_port[id - R_PORT1];
	case R_NETMODE: return s->net_mode;
	case R_WEB: return s->web;
	case R_PROTECT: return !s->web_protect;
	case R_WEBCONFIG: return s->web_config;
	case R_WEBEDIT: return s->web_edit;
	case R_WEBLOG: return s->web_log;
	case R_UPDBOOT: return s->upd_boot;
	case R_TCPWIN: return find(TCPWIN, LEN(TCPWIN), s->tcp_win);
	case R_TIMENET: return s->time_net;
	case R_TZ: return s->tz / 30 + 24;
	case R_DST: return s->dst;
	case R_MIDI: return find(SLOTS, LEN(SLOTS), s->midi_addr);
	case R_SERIAL: return find(SLOTS, LEN(SLOTS), s->ser_addr);
	case R_MIDIOUT: return s->midi_out;
	case R_MIDIVOL: return s->midi_volume / 5;
	case R_LANG: return s->lang;
	case R_CLOCK: return s->clock_mode;
	case R_THERM: return find(THERM, LEN(THERM), s->therm_limit);
	case R_LOG: return s->therm_log;
	}
	return -1;
}

bool CX16Menu::OptionName(int id, int i, char *b, size_t n)
{
	if (i < 0 || i >= OptionCount(id)) return false;
	static const char *const NAMES[][5][2] = {
		{ { "nítido", "sharp" }, { "suave", "soft" }, { "muy suave", "very soft" } },
		{ { "no", "off" }, { "suaves", "soft" }, { "fuertes", "strong" } },
		{ { "no", "off" }, { "sí", "on" }, { "solo leer", "read only" } },
		{ { "el sintetizador", "the synthesizer" }, { "USB", "USB" }, { "GPIO14", "GPIO14" } },
		{ { "automático", "automatic" }, { "el mínimo", "minimum" }, { "el máximo", "maximum" } },
		{ { "apagada", "off" }, { "automática", "automatic" }, { "WiFi", "WiFi" }, { "cable", "cable" } },
		{ { "no", "no" }, { "Europa", "Europe" }, { "siempre", "always" }, { "EE. UU.", "USA" } },
		{ { "4:3", "4:3" }, { "16:9", "16:9" } },
		{ { "la de la pantalla (suave)", "follow the display (smooth)" }, { "exacta (59,52 Hz)", "exact (59.52 Hz)" } },
		{ { "clavija de 3,5 mm", "3.5 mm jack" }, { "HDMI", "HDMI" } },
		{ { "protegidos", "protected" }, { "sin proteger", "not protected" } },
		{ { "español", "español" }, { "English", "English" } },
		{ { "65C02", "65C02" }, { "65C816", "65C816" } },
		{ { "con Fn (como viene)", "with Fn (as it comes)" }, { "sin Fn", "without Fn" } },
	};
	int t = -1;
	switch (id) {
	case R_SHARP: t = 0; break;
	case R_SCAN: t = 1; break;
	case R_WEB: t = 2; break;
	case R_MIDIOUT: t = 3; break;
	case R_CLOCK: t = 4; break;
	case R_NETMODE: t = 5; break;
	case R_DST: t = 6; break;
	case R_ASPECT: t = 7; break;
	case R_SYNC: t = 8; break;
	case R_AUDIO: t = 9; break;
	case R_PROTECT: t = 10; break;
	case R_LANG: t = 11; break;
	case R_CPU: t = 12; break;
	case R_K400: t = 13; break;
	}
	if (t >= 0) { snprintf(b, n, "%s", NAMES[t][i][g_lang ? 1 : 0]); return true; }
	switch (id) {
	case R_CACHE: snprintf(b, n, "%d MB", CACHE[i]); break;
	case R_RAM: snprintf(b, n, "%d KB", RAMBANKS[i] * 8); break;
	case R_KEYMAP: snprintf(b, n, "%s", g_keymaps[i]); break;
	case R_HDMI: snprintf(b, n, "%s", L(g_hdmi_modes[i].es, g_hdmi_modes[i].en)); break;
	case R_VOLUME: case R_MIDIVOL: snprintf(b, n, "%d %%", i * 5); break;
	case R_PORT1: case R_PORT2: case R_PORT3: case R_PORT4:
		if (i) snprintf(b, n, L("puerto %d", "port %d"), i);
		else snprintf(b, n, "%s", L("ninguno", "none"));
		break;
	case R_TZ: { int m = (i - 24) * 30; snprintf(b, n, "UTC%c%d:%02d", m < 0 ? '-' : '+', abs(m) / 60, abs(m) % 60); break; }
	case R_MIDI: case R_SERIAL:
		if (i) snprintf(b, n, L("en $%04X", "at $%04X"), SLOTS[i]);
		else snprintf(b, n, "%s", L("no", "off"));
		break;
	case R_THERM:
		if (i) snprintf(b, n, "%d °C", THERM[i]);
		else snprintf(b, n, "%s", L("no", "off"));
		break;
	case R_TCPWIN: snprintf(b, n, L("%d KB%s", "%d KB%s"), TCPWIN[i] * 1460 / 1024, i ? "" : L(" (la normal)", " (standard)")); break;
	default: snprintf(b, n, "%s", on_off(i)); break;
	}
	return true;
}

void CX16Menu::OptionSet(int id, int i)
{
	TSettings *s = m_pSet;
	if (i < 0 || i >= OptionCount(id)) return;
	switch (id) {
	case R_FAST: s->fast_load = i; machine_set_fast_load(s->fast_load); break;
	case R_RUN: s->run_prg = i; break;
	case R_CACHE: s->cache_mb = CACHE[i]; break;
	case R_RAM: s->ram_banks = RAMBANKS[i]; machine_set_ram((unsigned) s->ram_banks); m_bNeedReset = true; break;
	case R_CPU: s->cpu816 = i; machine_set_options(s->cpu816, s->midline, s->ym_irq); m_bNeedReset = true; break;
	case R_KEYMAP:
		s->keymap = i;
		machine_set_keymap((unsigned) s->keymap);
		m_pInput->SetLayout(s->keymap);
		m_bNeedReset = true;
		break;
	case R_K400: s->k400_fn = i; m_pInput->SetK400(i != 0); break;
	case R_MIDLINE: s->midline = i; machine_set_options(s->cpu816, s->midline, s->ym_irq); break;
	case R_YMIRQ: s->ym_irq = i; machine_set_options(s->cpu816, s->midline, s->ym_irq); break;
	case R_HDMI: s->hdmi_mode = i; break;
	case R_SHARP: s->sharp = i; m_pDisplay->SetPicture(s->video_mode, s->sharp != 0, s->int_scale); break;
	case R_INTSCALE: s->int_scale = i; m_pDisplay->SetPicture(s->video_mode, s->sharp != 0, s->int_scale); break;
	case R_ASPECT:                            /* same 640x480 picture; only the InfoFrame flag changes, no reboot */
		s->video_mode = i;
		m_pDisplay->SetPicture(s->video_mode, s->sharp != 0, s->int_scale);
		if (Info.boot_mode == 0 && !HdmiAspectApply((unsigned) s->video_mode)) {
			Status("%s", L("La salida HDMI no lo admite (¿modo DVI?)", "The HDMI output does not take it (DVI mode?)"));
		}
		break;
	case R_SCAN: s->scanlines = i; machine_set_scanlines((unsigned) s->scanlines); break;
	case R_SYNC:
		s->sync_video = !i;
		if (s->sync_video) m_pDisplay->SyncToDisplay(); else m_pDisplay->SyncOff();
		break;
	case R_AUDIO: s->hdmi_audio = i; break;
	case R_VOLUME: s->volume = i * 5; audio_set_volume((unsigned) s->volume); break;
	case R_PORT1: case R_PORT2: case R_PORT3: case R_PORT4: {
		int p = id - R_PORT1, old = s->pad_port[p];
		for (int j = 0; j < 4; j++) {     /* the other pad that had it takes the old one */
			if (j != p && i && s->pad_port[j] == i) s->pad_port[j] = old;
		}
		s->pad_port[p] = i;
		for (unsigned q = 0; q < 4; q++) machine_post_pad(q, false, 0);
		for (unsigned j = 0; j < 4; j++) {
			if (s->pad_port[j] && m_pInput->PadPresent(j)) machine_post_pad((unsigned) s->pad_port[j] - 1, true, 0);
		}
		break;
	}
	case R_NETMODE: s->net_mode = i; break;
	case R_WEB: s->web = i; break;
	case R_PROTECT: s->web_protect = !i; break;
	case R_WEBCONFIG: s->web_config = i; break;
	case R_WEBEDIT: s->web_edit = i; break;
	case R_WEBLOG: s->web_log = i; break;
	case R_UPDBOOT: s->upd_boot = i; break;
	case R_TCPWIN: s->tcp_win = TCPWIN[i]; break;
	case R_TIMENET: s->time_net = i; break;
	case R_TZ: s->tz = (i - 24) * 30; HostTimeZone(s->tz, s->dst); break;
	case R_DST: s->dst = i; HostTimeZone(s->tz, s->dst); break;
	case R_MIDI:
		if (i && SLOTS[i] == s->ser_addr) return;
		s->midi_addr = SLOTS[i];
		if (s->midi_addr && !midicard_has_sounds()) CMIDIIO::Get()->LoadSounds(s->sf2);
		Cards();
		break;
	case R_SERIAL: if (i && SLOTS[i] == s->midi_addr) return; s->ser_addr = SLOTS[i]; Cards(); break;
	case R_MIDIOUT:
		s->midi_out = i;
		Cards();
		break;
	case R_MIDIVOL: s->midi_volume = i * 5; midicard_volume((unsigned) s->midi_volume); break;
	case R_LANG: g_lang = s->lang = i; break;
	case R_CLOCK: s->clock_mode = i; break;
	case R_THERM: s->therm_limit = THERM[i]; break;
	case R_LOG: s->therm_log = i; break;
	}
}

void CX16Menu::Change(int id, int dir)
{
	int n = OptionCount(id), i = OptionGet(id), step = dir ? dir : 1;     /* Enter: the next one */
	if (id == R_VOLUME || id == R_MIDIVOL) {
		if (!dir) return;
		i += dir;
		OptionSet(id, i < 0 ? 0 : i >= n ? n - 1 : i);
	} else {
		i = i < 0 ? (step > 0 ? 0 : n - 1) : cycle(i, step, 0, n - 1);
		int other = id == R_MIDI ? m_pSet->ser_addr : id == R_SERIAL ? m_pSet->midi_addr : 0;
		if (other && SLOTS[i] == other) i = cycle(i, step, 0, n - 1);   /* taken by the other card */
		OptionSet(id, i);
	}
	m_bDirty = TRUE;
}

/* ---- for the web page ------------------------------------------------------------------------ */

const char *CX16Menu::PageTitle(int i)
{
	static const char *const ES[PgCount] = { "Inicio", "Discos", "Máquina", "Imagen", "Mandos", "Red", "Tarjetas", "Sistema" };
	static const char *const EN[PgCount] = { "Home", "Disks", "Machine", "Picture", "Pads", "Network", "Cards", "System" };
	return L(ES[i], EN[i]);
}

int CX16Menu::PageOptions(int page, TOption *o, int max)
{
	int oldPage = m_Page, n = 0;
	m_Page = page;                            /* the rows of that page, as the menu would show them */
	BuildPage();
	for (int i = 0; i < m_nRows && n < max; i++) {
		const TRow *r = &m_Rows[i];
		if (r->kind != KValue && r->kind != KOff) continue;
		if (r->id == R_WEB || r->id == R_PROTECT || r->id == R_WEBCONFIG || r->id == R_WEBEDIT || r->id == R_WEBLOG) continue;   /* only on the Pi */
		o[n].id = r->id;
		snprintf(o[n].label, sizeof o[n].label, "%s", r->label);
		o[n].reboot = find(REBOOT, LEN(REBOOT), r->id) >= 0;
		o[n].off = r->kind == KOff;
		o[n].current = OptionGet(r->id);
		o[n].count = OptionCount(r->id);
		n++;
	}
	m_Page = oldPage;
	BuildPage();
	return n;
}

void CX16Menu::ApplyOptions(const char *p)
{
	bool stop = !m_bOpen;
	if (stop) {                               /* as in the menu, with the X16 stopped */
		machine_request_pause(true);
		while (!machine_is_paused()) {
			machine_service_io();
			m_pDisplay->Poll();
			asm volatile("yield");
		}
	}
	while (*p) {
		int id = 0, i = 0;
		if (sscanf(p, "%d=%d", &id, &i) == 2 && OptionGet(id) != i) OptionSet(id, i);
		p = strchr(p, '&');
		if (!p) break;
		p++;
	}
	Save();
	if (stop) machine_request_pause(false);
	m_bDirty = TRUE;
}

void CX16Menu::Activate(int id)
{
	m_PageSel[m_Page] = m_nSel;
	switch (id) {
	case R_RESUME: m_bTabs = true; Close(); break;    /* (the next time, on the names of the pages) */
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
	case R_POWEROFF: Save(); m_bPowerOff = true; m_bReboot = TRUE; break;
	case R_UPDATE:
		if (CUpdate::Get()->GetFound()[0]) {
			snprintf(m_UpdTarget, sizeof m_UpdTarget, "%s", CUpdate::Get()->GetFound());
			OpenUpdate(UpdConfirm);
		} else {
			CUpdate::Get()->Check();          /* (or it is asking already) */
			OpenUpdate(UpdRun);
		}
		break;
	case R_UPDPKG:
		m_nUpdList = CUpdate::Get()->Packages(m_UpdList, 12);
		if (m_nUpdList) OpenUpdate(UpdList);
		else Status("%s", L("No hay ninguno: se guardan al actualizar", "There are none: they are kept when updating"));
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

/* the .bin files of the emulator itself: the ROM of the X16 and the memory of its clock */
static bool own_bin(const char *dir, const char *name)
{
	return !strcasecmp(dir, "SD:/x16") && (!strcasecmp(name, "rom.bin") || !strcasecmp(name, "nvram.bin"));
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
	CExclusions::Get()->Load();               /* excluir.txt, in case it changed */
	if (f_opendir(&dir, m_Dir) != FR_OK) {
		Status("%s", L("No se puede abrir la carpeta", "Cannot open the folder"));
		return;
	}
	while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0] && m_nEntries < MAX_ENTRIES) {
		if (fi.fattrib & (AM_HID | AM_SYS)) continue;
		bool isdir = fi.fattrib & AM_DIR, ok = isdir;
		if (CExclusions::Get()->IsExcluded(m_Dir, fi.fname, isdir)) continue;
		switch (m_Browse) {
		case BrowseImage: ok |= has_ext(fi.fname, ".img") || has_ext(fi.fname, ".iso") || has_ext(fi.fname, ".sdcard"); break;
		case BrowsePrg: ok |= has_ext(fi.fname, ".prg"); break;
		case BrowseCart: ok |= has_ext(fi.fname, ".crt") || (has_ext(fi.fname, ".bin") && !own_bin(m_Dir, fi.fname)); break;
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
	} else if (has_ext(path, ".crt") || has_ext(path, ".bin")) {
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
		if (!n) strcpy(m_pSet->hostname, "x16metalcircle");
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
		if (w->seen) snprintf(v, sizeof v, "        %4d dBm  %s%s", w->rssi, w->open ? L("abierta  ", "open  ") : "", w->saved ? L("guardada", "saved") : "");
		else snprintf(v, sizeof v, "%s", w->saved ? L("guardada, no se ve", "saved, out of sight") : "");
		bool sel = m_nTop + r == m_nSel;
		DrawRow(r, sel, w->ssid, v, C_FG, 320);
		if (w->seen) m_pDisplay->Text(320, 69 + r * 19, signal_name(w->rssi), signal_colour(w->rssi), sel ? C_SEL : C_BG);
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
	if (m_bTabs) {
		if (k == NavLeft || k == NavRight) {
			GoPage(m_Page + (k == NavLeft ? -1 : 1));
			return;
		}
		if (k == NavUp) return;
		if (k != NavBack) {
			m_bTabs = false;
			m_nSel = FirstRow();
			if (k == NavDown || k == NavEnter) return;
		}
	}
	switch (k) {
	case NavUp: case NavDown: {               /* information and what is in grey are skipped */
		int n = m_nSel, d = k == NavUp ? -1 : 1;
		do {
			n += d;
		} while (n >= 0 && n < m_nRows && !Selectable(n));
		if (Selectable(n)) m_nSel = n;
		else if (n < 0) m_bTabs = true;   /* above the first one: the names of the pages */
		break;
	}
	case NavLeft: case NavRight:
		if (r->kind == KValue) {
			Change(r->id, k == NavLeft ? -1 : 1);
		}                                 /* (another page: from their names, or with Tab) */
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
	if (m_pInput->NavWaiting()) m_nLastNav = CTimer::Get()->GetTicks();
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
		} else if (m_Screen == ScrConfirm) {      /* any key: the picture is seen */
			Save();                                     /* (with the way that worked) */
			remove(HDMI_MARK);
			m_Screen = ScrPage;
			Close();
		} else if (m_Screen == ScrUpdate) {
			NavUpdate(k);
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
	if (m_Screen == ScrConfirm) {
		int left = 15 - (int) ((now - m_nConfirmStart) / 100);
		if (left != m_nConfirmLeft) {
			m_nConfirmLeft = left;
			m_bDirty = TRUE;
			if (left <= 0) {                      /* nobody answers: the mode of before */
				m_bReverted = true;
				m_pSet->hdmi_mode = m_nOldMode;
				m_pSet->int_scale = m_nOldInt;
				Save();
				remove(HDMI_MARK);
				m_bReboot = TRUE;
			}
		}
	}
	if (m_Screen == ScrUpdate) StepUpdate();
	/* what was changed goes to the card a second after the last key: no need to close the menu */
	if (m_Screen != ScrConfirm && m_Screen != ScrUpdate && now - m_nLastNav >= 100 && memcmp(m_pSet, &m_Saved, sizeof m_Saved)) Save();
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
	char when[40] = "";
	if (!title) {
		if (HostTimeValid()) {
			uint8_t t[7];
			HostTimeGet(t);
			snprintf(when, sizeof when, "%02u/%02u/20%02u  %02u:%02u:%02u", t[2], t[1], t[0], t[4], t[5], t[6]);
		}
		title = when;
	}
	d->Clear(C_BG);
	d->FillRect(0, 0, CX16Display::W, 36, C_TITLE);
	d->Text(12, 2, "X16MetalCircle", C_HI, C_TITLE, 2);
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
	BuildPage();
	if (!Selectable(m_nSel)) m_nSel = FirstRow();
	DrawFrame();
	int x = 8;
	for (int i = 0; i < PgCount; i++) {
		const char *t = PageTitle(i);
		int w = m_pDisplay->TextWidth(t) + 16;
		u32 bg = i != m_Page ? C_BG : m_bTabs ? C_SEL : C_TITLE;
		m_pDisplay->FillRect(x, 44, w, 20, bg);
		m_pDisplay->Text(x + 8, 46, t, i == m_Page ? 0xFFFFFFFF : C_DIM, bg);
		x += w + 2;
	}
	int y = 74;
	for (int i = 0; i < m_nRows; i++) {
		const TRow *r = &m_Rows[i];
		if (r->kind == KSep) {
			m_pDisplay->FillRect(8, y + 6, 624, 1, C_TITLE);
			y += 14;
			continue;
		}
		bool sel = i == m_nSel && !m_bTabs;
		u32 bg = sel ? C_SEL : C_BG;
		char v[96];
		snprintf(v, sizeof v, r->kind == KValue && sel ? "< %s >" : "%s", r->value);
		if (sel) m_pDisplay->FillRect(8, y, 624, 18, bg);
		m_pDisplay->Text(16, y + 1, r->label, r->kind == KOff ? C_OFF : r->kind == KInfo ? C_DIM : C_FG, bg);
		if (r->kind == KValue && Pending(r->id)) m_pDisplay->Text(16 + m_pDisplay->TextWidth(r->label) + 6, y + 1, "*", C_WARN, bg);
		m_pDisplay->Text(r->label[0] ? 296 : 16, y + 1, v, sel ? 0xFFFFFFFF : r->kind == KOff ? C_OFF : C_HI, bg);
		y += 19;
	}
	if (m_bTabs) {
		Footer(L("Izquierda y derecha: página   Abajo: opciones   Esc: volver", "Left and right: page   Down: options   Esc: back"),
		       L("Izquierda y derecha: otra página.", "Left and right: another page."));
	} else {
		Footer(L("Flechas: mover y cambiar   Enter: elegir   Tab: otra página   Esc: volver",
		         "Arrows: move and change   Enter: choose   Tab: next page   Esc: back"), m_Rows[m_nSel].help);
	}
	if (!m_Status[0]) {                       /* what waits for a restart, on every page */
		if (NeedsReboot()) m_pDisplay->Text(12, 442, L("* Hay que reiniciar la Raspberry para aplicar cambios: está en Inicio.", "* Restart the Raspberry to apply changes: it is in Home."), C_WARN, C_BG);
		else if (m_bNeedReset) m_pDisplay->Text(12, 442, L("Al salir del menú, el X16 se reinicia para aplicar los cambios.", "On leaving the menu, the X16 resets to apply the changes."), C_WARN, C_BG);
	}
}

/* the first start with another HDMI mode */
void CX16Menu::ConfirmDisplay(int nOldMode, int nOldIntScale)
{
	m_nOldInt = nOldIntScale;
	m_nOldMode = nOldMode >= 0 && nOldMode < HDMI_MODES ? nOldMode : 0;
	Open();
	m_Screen = ScrConfirm;
	m_nConfirmStart = CTimer::Get()->GetTicks();
	m_nConfirmLeft = 15;
}

void CX16Menu::DrawConfirm(void)
{
	char t[100];
	DrawFrame(L("Modo HDMI", "HDMI mode"));
	snprintf(t, sizeof t, L("Modo nuevo: %s%s", "New mode: %s%s"), L(g_hdmi_modes[m_pSet->hdmi_mode].es, g_hdmi_modes[m_pSet->hdmi_mode].en),
	         m_pSet->hdmi_mode && m_pSet->int_scale ? L(", píxeles iguales", ", equal pixels") : "");
	m_pDisplay->Text(16, 120, t, C_HI, C_BG);
	m_pDisplay->Text(16, 160, L("¿Se ve bien? Pulsa Enter para quedarte con él.", "Can you see it? Press Enter to keep it."), C_FG, C_BG);
	snprintf(t, sizeof t, L("Si no, en %d segundos vuelve %s y la Raspberry se reinicia.", "If not, in %d seconds %s comes back and the Raspberry restarts."),
	         m_nConfirmLeft < 0 ? 0 : m_nConfirmLeft, m_nOldMode == m_pSet->hdmi_mode ? L("lo de antes", "what was before") : L(g_hdmi_modes[m_nOldMode].es, g_hdmi_modes[m_nOldMode].en));
	m_pDisplay->Text(16, 190, t, C_FG, C_BG);
	Footer(L("Enter: quedarse con el modo nuevo", "Enter: keep the new mode"), "");
}

/* ---- updates (update/update.h does the work, this shows it) ------------------------------- */

void CX16Menu::OpenUpdate(TUpdStep step)
{
	m_UpdStep = step;
	m_nSel = m_nTop = 0;
	m_nUpdDone = 0;
	m_Status[0] = 0;
	m_Screen = ScrUpdate;
	m_bDirty = TRUE;
}

void CX16Menu::UpdateUnfinished(void)
{
	Open();
	m_Page = PgSystem;
	OpenUpdate(UpdPartial);
}

int CX16Menu::UpdateAnswers(const char *a[], int max)
{
	static char install[60];
	int n = 0;
	switch (m_UpdStep) {
	case UpdList:
		for (; n < m_nUpdList && n < max; n++) a[n] = m_UpdList[n];
		break;
	case UpdConfirm:
		a[n++] = L("No", "No");
		a[n++] = L("Sí, instalarla", "Yes, install it");
		break;
	case UpdPartial:
		a[n++] = L("Instalarla otra vez", "Install it again");
		a[n++] = L("Seguir así", "Go on as it is");
		break;
	case UpdRun:
		switch (CUpdate::Get()->GetState()) {
		case CUpdate::Newer:
			snprintf(install, sizeof install, L("Instalar la %s", "Install %s"), CUpdate::Get()->GetFound());
			a[n++] = install;
			a[n++] = L("Ahora no", "Not now");
			break;
		case CUpdate::Partial:
			a[n++] = L("Reintentar", "Try again");
			a[n++] = L("Seguir (queda a medias)", "Go on (it stays half done)");
			break;
		case CUpdate::Idle: case CUpdate::Latest: case CUpdate::Unchanged: case CUpdate::Failed:
			a[n++] = L("Volver", "Back");
			break;
		default: break;
		}
	}
	return n;
}

void CX16Menu::NavUpdate(TNavKey k)
{
	CUpdate *u = CUpdate::Get();
	const char *a[12];
	int n = UpdateAnswers(a, 12);
	if (k == NavBack) {
		if (u->IsBusy() && u->GetState() != CUpdate::Downloading) return;                  /* it must end */
		if (m_UpdStep == UpdRun) u->Cancel();
		u->Forget();
		Back();
		return;
	}
	if (k != NavEnter) {
		if (n) NavList(k, n);
		return;
	}
	if (m_nSel >= n) return;
	if (m_UpdStep == UpdList) {
		snprintf(m_UpdTarget, sizeof m_UpdTarget, "%s", m_UpdList[m_nSel]);
		OpenUpdate(UpdConfirm);
		return;
	}
	bool go = false;
	if (m_UpdStep == UpdConfirm) {
		go = m_nSel == 1;
	} else if (m_nSel == 0 && m_UpdStep == UpdPartial) {
		snprintf(m_UpdTarget, sizeof m_UpdTarget, "%s", u->GetUnfinished());
		go = true;
	} else if (m_nSel == 0 && (u->GetState() == CUpdate::Newer || u->GetState() == CUpdate::Partial)) {
		snprintf(m_UpdTarget, sizeof m_UpdTarget, "%s", u->GetState() == CUpdate::Newer ? u->GetFound() : u->GetTarget());
		go = true;
	}
	if (!go) {
		u->Forget();
		Back();
		return;
	}
	if (plat_card_lent() || !strcmp(m_pSet->disk, DISK_CARD)) {      /* the X16 would see its files change */
		Back();
		Status("%s", L("Antes quita la tarjeta de la Pi como disco (página Discos)", "First eject the Pi's card as the disk (Disks page)"));
		return;
	}
	Save();
	machine_save_cart();
	machine_flush_disk();
	if (u->Install(m_UpdTarget)) {
		OpenUpdate(UpdRun);
	} else {
		Back();
		Status("%s", L("Aún se está con lo anterior: prueba en unos segundos", "It is still busy: try again in a few seconds"));
	}
}

void CX16Menu::StepUpdate(void)
{
	unsigned now = CTimer::Get()->GetTicks();
	if (now - m_nLastTick >= 25) m_bDirty = TRUE;     /* live */
	if (m_UpdStep == UpdRun && CUpdate::Get()->GetState() == CUpdate::Done) {
		if (!m_nUpdDone) m_nUpdDone = now | 1;
		if (now - m_nUpdDone >= 800) m_bReboot = TRUE;    /* what is on the card is not what is running */
	}
}

void CX16Menu::DrawUpdate(void)
{
	CX16Display *d = m_pDisplay;
	const CUpdate *u = CUpdate::Get();
	char t[200] = "", t2[120] = "";
	int percent = -1;
	const char *keys = L("Flechas: mover   Enter: elegir   Esc: volver", "Arrows: move   Enter: choose   Esc: back");
	DrawFrame(L("Actualizar", "Update"));
	switch (m_UpdStep) {
	case UpdList:
		snprintf(t, sizeof t, "%s", L("¿Qué versión quieres instalar?", "Which version do you want to install?"));
		snprintf(t2, sizeof t2, L("Ahora tienes la %s.", "You have %s now."), Info.version);
		break;
	case UpdConfirm:
		snprintf(t, sizeof t, L("¿Instalar la %s? Ahora tienes la %s.", "Install %s? You have %s now."), m_UpdTarget, Info.version);
		snprintf(t2, sizeof t2, "%s", L("Al terminar, la Raspberry se reinicia. Tus ajustes y discos no se tocan.", "The Raspberry restarts when it ends. Settings and disks stay as they are."));
		break;
	case UpdPartial:
		snprintf(t, sizeof t, L("La instalación de la %s se quedó a medias.", "The installation of %s was left half done."), u->GetUnfinished());
		snprintf(t2, sizeof t2, "%s", L("Conviene terminarla: el paquete está en la carpeta update.", "It should be finished: the package is in the update folder."));
		break;
	case UpdRun:
		switch (u->GetState()) {
		case CUpdate::Asking:
			snprintf(t, sizeof t, "%s", L("Preguntando a GitHub...", "Asking GitHub..."));
			snprintf(t2, sizeof t2, L("%u segundos", "%u seconds"), u->GetSeconds());
			keys = L("Esc: volver", "Esc: back");
			break;
		case CUpdate::Newer:
			snprintf(t, sizeof t, L("Hay una versión nueva: la %s. Tienes la %s.", "There is a new version: %s. You have %s."), u->GetFound(), Info.version);
			snprintf(t2, sizeof t2, "%s", L("Al terminar, la Raspberry se reinicia. Tus ajustes y discos no se tocan.", "The Raspberry restarts when it ends. Settings and disks stay as they are."));
			break;
		case CUpdate::Latest:
			snprintf(t, sizeof t, L("Ya tienes la última versión, la %s.", "You have the last version already, %s."), Info.version);
			break;
		case CUpdate::Downloading:
			snprintf(t, sizeof t, L("Descargando la %s...", "Downloading %s..."), u->GetTarget());
			if (u->GetTotal()) {
				percent = (int) (u->GetDone() * 100ull / u->GetTotal());
				snprintf(t2, sizeof t2, L("%u de %u KB", "%u of %u KB"), u->GetDone(), u->GetTotal());
			} else {
				snprintf(t2, sizeof t2, L("%u segundos", "%u seconds"), u->GetSeconds());
			}
			keys = L("Esc: cancelar", "Esc: cancel");
			break;
		case CUpdate::Checking: case CUpdate::Installing:
			snprintf(t, sizeof t, u->GetState() == CUpdate::Checking ? L("Comprobando el paquete de la %s...", "Checking the package of %s...")
			                                                         : L("Instalando la %s...", "Installing %s..."), u->GetTarget());
			percent = u->GetTotal() ? (int) (u->GetDone() * 100 / u->GetTotal()) : 0;
			snprintf(t2, sizeof t2, "%s", L("No apagues la Raspberry.", "Do not turn the Raspberry off."));
			keys = "";
			break;
		case CUpdate::Done: {
			int left = m_nUpdDone ? 8 - (int) ((CTimer::Get()->GetTicks() - m_nUpdDone) / 100) : 8;
			snprintf(t, sizeof t, L("Instalada la %s: %u ficheros cambiados.", "%s is installed: %u files changed."), u->GetTarget(), u->GetResult().nChanged);
			snprintf(t2, sizeof t2, L("La Raspberry se reinicia en %d s...", "The Raspberry restarts in %d s..."), left < 0 ? 0 : left);
			for (unsigned i = 0; i < u->GetResult().nNotes; i++) {
				char note[120];
				snprintf(note, sizeof note, L("El tuyo sigue igual; el nuevo es %s", "Yours stays as it was; the new one is %s"), u->GetResult().Notes[i]);
				d->Text(16, 200 + (int) i * 20, note, C_FG, C_BG);
			}
			keys = "";
			break;
		}
		case CUpdate::Unchanged:
			snprintf(t, sizeof t, L("Nada que cambiar: la tarjeta ya tenía la %s.", "Nothing to change: the card had %s already."), u->GetTarget());
			break;
		case CUpdate::Partial:
			snprintf(t, sizeof t, L("No se ha podido copiar %s.", "%s could not be copied."), u->GetText());
			snprintf(t2, sizeof t2, "%s", L("La instalación está a medias. ¿Está llena la tarjeta?", "The installation is half done. Is the card full?"));
			break;
		case CUpdate::Failed:
			snprintf(t, sizeof t, "%s", L("No se ha podido, y no se ha cambiado nada:", "It did not work, and nothing was changed:"));
			snprintf(t2, sizeof t2, "%s", u->GetText());
			break;
		case CUpdate::Idle:
			break;
		}
	}
	d->Text(16, 80, t, C_HI, C_BG);
	if (d->TextWidth(t2) > 608) {                     /* two lines */
		char *cut = t2 + 74;
		while (cut > t2 && *cut != ' ') cut--;
		*cut = 0;
		d->Text(16, 130, cut + 1, C_FG, C_BG);
	}
	d->Text(16, 110, t2, C_FG, C_BG);
	if (percent >= 0) {
		if (percent > 100) percent = 100;
		d->FillRect(16, 150, 608, 18, C_TITLE);
		d->FillRect(18, 152, 604 * percent / 100, 14, C_HI);
	}
	const char *a[12];
	int n = UpdateAnswers(a, 12);
	if (m_nSel >= n) m_nSel = n ? n - 1 : 0;
	for (int i = 0; i < n; i++) DrawRow(5 + i, i == m_nSel, a[i], "", C_FG);
	Footer(keys, "");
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
	case ScrConfirm: DrawConfirm(); break;
	case ScrUpdate: DrawUpdate(); break;
	}
	m_pDisplay->Present();
}

void CX16Menu::DrawAbout(void)
{
	DrawFrame(L("Acerca de X16MetalCircle", "About X16MetalCircle"));
	char t[80];
	snprintf(t, sizeof t, "X16MetalCircle %s", Info.version ? Info.version : "");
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
	static const char *const T_ES[] = { "Elegir disco (.img)", "Cargar un programa (.prg)", "Elegir cartucho (.crt, .bin)", "Elegir sonidos MIDI (.sf2)" };
	static const char *const T_EN[] = { "Choose disk (.img)", "Load a program (.prg)", "Choose cartridge (.crt, .bin)", "Choose MIDI sounds (.sf2)" };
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
