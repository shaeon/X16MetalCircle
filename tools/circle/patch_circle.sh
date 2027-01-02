#!/bin/bash
#
# patch_circle.sh <Circle folder> - builds Circle's WiFi driver and wpa_supplicant
# with the improvements made for ZXMetalCircle (by Shaeon, GPL-3.0-or-later): state of
# the connection, list of networks, time limits for the chip and tolerant DHCP.
# (The options of FatFs are set in build.sh, before newlib.) Can be run again: it only does what is missing.
#
set -e
C="$1"
HERE="$(cd "$(dirname "$0")" && pwd)"
JOBS="${JOBS:-$(nproc)}"

# Pantalla Sistema: el nombre de la red WiFi y su señal. Se añaden dos
# funciones al controlador de la WiFi de Circle (tools/circle/ether4330_zxmc.c)
# y una línea que guarda su controlador al crearlo.
if ! grep -q "zxmc_ether4330_ctlr" "$C/addon/wlan/ether4330.c"; then
	sed -i 's/^\tedev->ctlr = ctlr;$/\tedev->ctlr = ctlr;\n\t{ extern void *zxmc_ether4330_ctlr; zxmc_ether4330_ctlr = ctlr; }/' \
		"$C/addon/wlan/ether4330.c"
	cat "$HERE/ether4330_zxmc.c" >> "$C/addon/wlan/ether4330.c"
	grep -q "zxmc_ether4330_ctlr = ctlr" "$C/addon/wlan/ether4330.c" \
		|| { echo "No se pudo añadir lo de la WiFi a ether4330.c"; exit 1; }
	make -C "$C/addon/wlan" -j"$JOBS" > /dev/null
fi

# Estado de la conexión WiFi (buscando, conectando, contraseña rechazada)
# y búsqueda de redes: unas funciones al final de main_circle.cpp de
# wpa_supplicant (tools/circle/wpa_zxmc_main.cpp) y otra en events.c que
# apunta cuando la red rechaza la contraseña (tools/circle/wpa_zxmc_events.c),
# con su llamada después de wpas_notify_psk_mismatch. Si main_circle.cpp
# tiene las de una versión anterior (sin zxmc_wpa_get_bss), se quitan antes
# de poner las nuevas (compilaciones incrementales).
W="$C/addon/wlan/hostap/wpa_supplicant"
if ! grep -q "zxmc_wpa_get_bss" "$W/main_circle.cpp"; then
	N=$(grep -n "ZXMetalCircle: lo añade build.sh" "$W/main_circle.cpp" | head -1 | cut -d: -f1)
	if [ -n "$N" ]; then
		head -n $((N - 3)) "$W/main_circle.cpp" > "$W/main_circle.cpp.tmp"
		mv "$W/main_circle.cpp.tmp" "$W/main_circle.cpp"
	fi
	cat "$HERE/wpa_zxmc_main.cpp" >> "$W/main_circle.cpp"
	make -C "$W" -f Makefile.circle -j"$JOBS" > /dev/null
fi
if ! grep -q "zxmc_wpa_psk_mismatch" "$W/events.c"; then
	sed -i '1i void zxmc_wpa_psk_mismatch (void *p);' "$W/events.c"
	sed -i 's/^\(\t*\)wpas_notify_psk_mismatch(wpa_s);$/&\n\1zxmc_wpa_psk_mismatch(wpa_s);/' "$W/events.c"
	cat "$HERE/wpa_zxmc_events.c" >> "$W/events.c"
	[ "$(grep -c "zxmc_wpa_psk_mismatch(wpa_s);" "$W/events.c")" = 1 ] \
		|| { echo "No se pudo añadir lo de la WiFi a events.c"; exit 1; }
	make -C "$W" -f Makefile.circle -j"$JOBS" > /dev/null
fi
# Registro de la WiFi (wifilog=): los mensajes de wpa_supplicant, lo que
# escribe el controlador del chip y los eventos del firmware van también a
# un búfer que el emulador pasa a SD:/wifi-diag.txt (tools/circle/wpa_zxmc_debug.c,
# al final de wpa_debug_circle.c; y una llamada en p9util.cpp y otra en
# ether4330.c). Si wpa_debug_circle.c tiene el de una versión anterior (sin
# zxmc_escan_count, que cuenta las redes de cada búsqueda), se quita antes
# de poner el nuevo.
WDBG="$C/addon/wlan/hostap/src/utils/wpa_debug_circle.c"
if ! grep -q "zxmc_escan_count" "$WDBG"; then
	if grep -q "zxmc_wpa_vprintf (level, fmt, ap);" "$WDBG"; then
		N=$(grep -n "ZXMetalCircle: lo añade build.sh" "$WDBG" | head -1 | cut -d: -f1)
		head -n $((N - 3)) "$WDBG" > "$WDBG.tmp" && mv "$WDBG.tmp" "$WDBG"
	else
		sed -i 's/^#include "common.h"$/&\nvoid zxmc_wpa_vprintf (int level, const char *fmt, va_list ap);/' "$WDBG"
		sed -i 's/^\t\tvprintf (fmt, ap);$/\t\tzxmc_wpa_vprintf (level, fmt, ap);/' "$WDBG"
	fi
	cat "$HERE/wpa_zxmc_debug.c" >> "$WDBG"
	[ "$(grep -c "zxmc_wpa_vprintf (level, fmt, ap);" "$WDBG")" = 2 ] \
		|| { echo "No se pudo añadir el registro de la WiFi a wpa_debug_circle.c"; exit 1; }
	make -C "$W" -f Makefile.circle -j"$JOBS" > /dev/null
fi
WP9="$C/addon/wlan/p9util.cpp"
WETH="$C/addon/wlan/ether4330.c"
if ! grep -q "zxmc_wlan_log" "$WP9" || ! grep -q "zxmc_wlan_event" "$WETH"; then
	if ! grep -q "zxmc_wlan_log" "$WP9"; then
		sed -i '1i extern "C" void zxmc_wlan_log (const char *pText);' "$WP9"
		sed -i 's/^\t\tCLogger::Get ()->Write (From, LogDebug, "%s", pLine);$/&\n\t\tzxmc_wlan_log (pLine);/' "$WP9"
	fi
	if ! grep -q "zxmc_wlan_event" "$WETH"; then
		sed -i '1i void zxmc_wlan_event (const char *name, long event, long status, int flags, long reason);' "$WETH"
		sed -i 's/^\treason = nhgetl(p + 12);$/&\n\tzxmc_wlan_event(evstring(event), event, status, flags, reason);/' "$WETH"
	fi
	[ "$(grep -c "zxmc_wlan_log (pLine);" "$WP9")" = 2 ] \
	&& [ "$(grep -c "zxmc_wlan_event(evstring(event)" "$WETH")" = 1 ] \
		|| { echo "No se pudo añadir el registro de la WiFi al controlador del chip"; exit 1; }
	make -C "$C/addon/wlan" -j"$JOBS" > /dev/null
fi

# Órdenes al chip de la WiFi con tiempo máximo: wlcmd (ether4330.c) esperaba
# la respuesta del chip sin límite, y si se perdía, la tarea que la pidió se
# quedaba colgada para siempre (wpa_supplicant al poner las claves tras el
# mensaje 3: «conectando...» hasta reiniciar). Ahora, a los 5 s, error
# («wlcmd timeout»), que wpa_supplicant ve como un fallo normal y reintenta.
# Antes de cada orden se tira la respuesta de una anterior que llegara tarde.
if ! grep -q "zxmc_wlcmd_timeout" "$WETH"; then
	sed -i 's/^\tput2(q->id, ++ctl->reqid);$/\tif(ctl->rsp != nil){ freeb(ctl->rsp); ctl->rsp = nil; }\t\/* zxmc_wlcmd_timeout *\/\n&/' "$WETH"
	sed -i 's/^\tsleep(&ctl->cmdr, cmddone, ctl);$/\ttsleep(\&ctl->cmdr, cmddone, ctl, 5000);\n\tif(ctl->rsp == nil){\n\t\tprint("ether4330: cmd %d: el chip no responde\\n", op);\n\t\terror("wlcmd timeout");\n\t}/' "$WETH"
	[ "$(grep -c "zxmc_wlcmd_timeout" "$WETH")" = 1 ] \
	&& [ "$(grep -c "tsleep(&ctl->cmdr, cmddone, ctl, 5000);" "$WETH")" = 1 ] \
		|| { echo "No se pudo poner el tiempo máximo a las órdenes de la WiFi (ether4330.c)"; exit 1; }
	make -C "$C/addon/wlan" -j"$JOBS" > /dev/null
fi

# Asociarse a la red («join», ether4330.c) también con tiempo máximo: wljoin
# esperaba sin límite el evento del chip que dice cómo ha ido (E_SET_SSID),
# y si no llegaba, wpa_supplicant se quedaba en «conectando a ...» para
# siempre. A los 15 s, error (wpa_supplicant: «Association request to the
# driver failed», y lo vuelve a intentar). Antes de cada «join» se olvida un
# evento que llegara tarde del anterior (o de un cambio de punto de acceso).
if ! grep -q "zxmc_join_timeout" "$WETH"; then
	sed -i 's/^\twlsetvar(ctl, "join", params, chan? sizeof params : sizeof params - 4);$/\tctl->joinstatus = 0;\t\/* zxmc_join_timeout *\/\n&/' "$WETH"
	sed -i 's/^\tsleep(&ctl->joinr, joindone, ctl);$/\ttsleep(\&ctl->joinr, joindone, ctl, 15000);\n\tif(ctl->joinstatus == 0)\n\t\tprint("ether4330: join: el chip no responde\\n");/' "$WETH"
	[ "$(grep -c "zxmc_join_timeout" "$WETH")" = 1 ] \
	&& [ "$(grep -c "tsleep(&ctl->joinr, joindone, ctl, 15000);" "$WETH")" = 1 ] \
		|| { echo "No se pudo poner el tiempo máximo al join de la WiFi (ether4330.c)"; exit 1; }
	make -C "$C/addon/wlan" -j"$JOBS" > /dev/null
fi

# DHCP con un checksum UDP mal puesto: hay routers que mandan la oferta de
# DHCP con un checksum UDP fijo y erróneo; Circle la tiraba y la Pi se
# quedaba sin IP («conectando» para siempre). En el puerto del cliente de
# DHCP (68) se acepta: DHCP ya comprueba lo suyo (el número de la petición
# y la MAC), y la red ya comprueba la trama (CRC de Ethernet, FCS de la
# WiFi). Del parche 0002 de MetalNext (David Crespo, GPLv3); se quita
# cuando esté en Circle.
UDPC="$C/lib/net/udpconnection.cpp"
if ! grep -q "zxmc_dhcp_checksum" "$UDPC"; then
	sed -i 's/^\tif (pHeader->nChecksum != UDP_CHECKSUM_NONE)$/\tif (   pHeader->nChecksum != UDP_CHECKSUM_NONE\t\/\/ zxmc_dhcp_checksum\n\t    \&\& m_nOwnPort != 68)/' "$UDPC"
	[ "$(grep -c "zxmc_dhcp_checksum" "$UDPC")" = 1 ] \
	&& [ "$(grep -c "m_nOwnPort != 68)" "$UDPC")" = 1 ] \
		|| { echo "No se pudo aceptar el checksum de DHCP (udpconnection.cpp)"; exit 1; }
	make -C "$C/lib/net" -j"$JOBS" > /dev/null
fi
# La velocidad del enlace y el canal de la WiFi, para las medidas de red del registro
if ! grep -q "^ether4330_get_link" "$WETH"; then
	cat "$HERE/ether4330_zxmc_link.c" >> "$WETH"
fi

# La ventana de recepción de TCP (lo que el otro puede mandar sin esperar
# respuesta), fija en Circle en 10 segmentos: el emulador la puede cambiar al
# arrancar (10 a 44). Y dos contadores para el registro: los segmentos que la
# Pi ha tenido que repetir y los que le han llegado fuera de orden.
TCPC="$C/lib/net/tcpconnection.cpp"
if ! grep -q "zxmc_tcp_window" "$TCPC"; then
	sed -i 's/^#define TCP_CONFIG_WINDOW\t\t(TCP_CONFIG_MSS \* 10)$/unsigned g_nZXTCPWindow = TCP_CONFIG_MSS * 10;\t\/\/ zxmc_tcp_window\n#define TCP_CONFIG_WINDOW\t\tg_nZXTCPWindow/' "$TCPC"
	[ "$(grep -c "^#define TCP_CONFIG_WINDOW\s*g_nZXTCPWindow$" "$TCPC")" = 1 ] \
		|| { echo "No se pudo hacer elegible la ventana de TCP (tcpconnection.cpp)"; exit 1; }
fi
if ! grep -q "g_nZXTCPResent" "$TCPC"; then
	sed -i 's/^#define TCP_CONFIG_WINDOW\t\tg_nZXTCPWindow$/&\nunsigned g_nZXTCPResent = 0;\nunsigned g_nZXTCPOutOfOrder = 0;/' "$TCPC"
	sed -i 's/^\tSendSegment (nFlags, m_nSND_UNA, m_nRCV_NXT, pNetBuffer2);$/&\n\tg_nZXTCPResent++;/' "$TCPC"
	sed -i 's/^\t\t\t\tif (   nDataLength > 0$/\t\t\t\tif (nDataLength > 0) g_nZXTCPOutOfOrder++;\n&/' "$TCPC"
	[ "$(grep -c "g_nZXTCPResent" "$TCPC")" = 2 ] && [ "$(grep -c "g_nZXTCPOutOfOrder" "$TCPC")" = 2 ] \
		|| { echo "No se pudieron poner los contadores de TCP (tcpconnection.cpp)"; exit 1; }
fi
# Un paquete perdido al final de una subida: al llegar el repetido, Circle solo
# avisaba a quien espera si llevaba la marca PSH, y la web se quedaba parada al
# 100 % con todo ya recibido. Ahora avisa también entonces (lo encontró Ximo).
if ! grep -q "zxmc_tcp_wake" "$TCPC"; then
	patch -d "$C" -p1 -s < "$HERE/tcp_zxmc_wake.patch" \
		|| { echo "No se pudo aplicar tcp_zxmc_wake.patch a Circle"; exit 1; }
fi

# Un error del chip de la WiFi ya no para el emulador: las tareas que no son del
# controlador (la web, la red, wpa_supplicant) compartían una sola pila de errores
# y, como se alternan mientras esperan al chip, el de una podía saltar a la función
# de otra. Ahora cada una tiene la suya, y wlcmd suelta pktlock si falla a medias.
if ! grep -q "task_errstack_t" "$C/addon/wlan/p9proc.cpp"; then
	patch -d "$C" -p1 -s < "$HERE/wlan_zxmc_errors.patch" \
		|| { echo "No se pudo aplicar wlan_zxmc_errors.patch a Circle"; exit 1; }
fi
make -C "$C/lib/net" -j"$JOBS" > /dev/null
make -C "$C/addon/wlan" -j"$JOBS" > /dev/null
make -C "$C/addon/wlan/hostap/wpa_supplicant" -f Makefile.circle -j"$JOBS" > /dev/null
