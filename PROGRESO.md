# x16metal: progreso y pendientes

## Prueba 1 (22/12/2026)
Hecho:
- Pi 4 (kernel8-rpi4.img) además de Pi 3; una sola tarjeta.
- Reloj automático (src/governor.c), límite de temperatura por pasos, registro x16/temp.csv.
- Dibujo: cuadros sin cambios, RGB565, líneas completas rápidas, registros FX sin redibujar.
- WAI de golpe; los STEP del diario, juntos; USB a 100 Hz.
- Ratón: machine.c no llamaba a mouse_send_state().
- Warp solo al cargar desde BASIC (Second Reality se congelaba al leer del disco).
- Bloqueos posibles al abrir el menú o cambiar de disco mientras se lee la tarjeta.
- Sprites que leían fuera de los 128 KB de VRAM.

Comprobado: 1500 secuencias de registros al azar iguales al dibujo original; Second Reality
entera, Planet X16 y Robots (portada) en el PC; arranque, teclado, ratón y menú en QEMU (Pi 3);
arranque en QEMU (Pi 4, sin USB).

Pendiente:
- Resultado de Fernando en Pi 3 y Pi 4 (temp.csv, sonido, ratón, Second Reality).
- Paso 3: acelerar el 65C02 y el PSG para que más programas quepan a 600 MHz.
- ROBOTSMIDI: la tarjeta MIDI no está emulada.
- El X16 va a 59,5 Hz y la pantalla a 60: un cuadro repetido cada par de segundos.
