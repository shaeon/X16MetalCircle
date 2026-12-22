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

Resultado de Fernando (Pi 3): 45 grados en BASIC a 600 MHz, 62 como mucho; la demo se cortaba
en la chica del caballo (tras las olas) y en los créditos.

## Prueba 2 (22/12/2026)
- El reloj bajaba a los 3 s y no subía a tiempo: 10-17 cuadros perdidos en cada miniatura de los
  créditos (simulado con los tiempos de la demo). Ahora: 20 s antes de bajar, y al máximo si se pierde uno.
- framesync: un cuadro por barrido de la pantalla (antes 59,52 frente a 60 Hz). Cuatro páginas.
- Sonido: audio_servo() mantiene el búfer a medias; búfer de 63 ms.
- temp.csv: se escribe en momentos tranquilos; columnas nuevas (repetidos, us por cuadro, huecos, saltos).

Pendiente:
- Resultado de la prueba 2 (temp.csv de la demo entera, Pi 4).
- Menú nuevo, carpeta de la SD como disco, red, MIDI (valorado, falta el visto bueno de Fernando).
- Paso 3: acelerar el 65C02 y el PSG para que más programas quepan a 600 MHz.
- ROBOTSMIDI: la tarjeta MIDI no está emulada.
