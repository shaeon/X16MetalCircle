# X16MetalCircle

[*Read in English*](README.md)

Emulador bare-metal del **Commander X16** para Raspberry Pi 3, 4 y 5: un port de [x16-emulator, de la X16Community](https://github.com/X16Community/x16-emulator), sobre la librería [Circle](https://github.com/rsta2/circle) de Rene Stange, al estilo de [ZXMetalCircle](https://github.com/shaeon/ZXMetalCircle).

No necesita Linux: la Pi arranca directamente en el emulador desde la tarjeta SD.

Port inicial a la Raspberry Pi: **Fernando Mosquera** ([benitoss](https://github.com/benitoss)). Mejoras y versión actual: **Shaeon (Carlos Palmero)** ([shaeon](https://github.com/shaeon)).

**Grupo de Telegram**: dudas, pruebas y novedades en <https://t.me/x16MetalCircle>

> **Versión 1.0.5 prueba 1 (enero de 2027).** Probada en una Raspberry Pi 3, en una Raspberry Pi 4 y en una Raspberry Pi 5. La WiFi, el MIDI por USB y GPIO y el adaptador serie USB aún no están confirmados en placas reales: si los pruebas, cuéntanoslo.

## Agradecimientos

- A **Michael Steil** y la **X16Community**, por **x16-emulator**, el emulador original del que sale este port.
- A **Frank van den Hoef**, por **VERA**, el chip de vídeo y sonido del X16, y su emulación.
- A **MooingLemur** (tarjetas MIDI y serie) y **Stephen Horn** (cartuchos).
- A **Mike Chambers** y **Paul Robson**, por el procesador 65C02.
- A **Aaron Giles**, por **ymfm**, el sonido del YM2151.
- A **Rene Stange**, por **Circle**, sobre la que está hecho todo, y a **Stephan Mühlstrasser**, por **circle-stdlib**.
- A **David Murray** (The 8-Bit Guy), por la idea del Commander X16.
- A **Bernhard Schelling** y **Steve Folta** (**TinySoundFont**) y a **Tim Brechbill** (**TimGM6mb**), por el sintetizador MIDI y sus sonidos.
- A **Bo Zimmerman**, por **Zimodem**, el modelo del módem.
- A **Jouni Malinen** y otros (**wpa_supplicant**) y a **ChaN** (**FatFs**).
- Al grupo de **RetroWiki** (https://www.retrowiki.es), por su ayuda y por mantener viva la comunidad.
- Y a todos los que lo prueban, avisan de fallos y ayudan.

Los créditos y la licencia también se ven en el propio emulador: F12, Sistema, «Acerca de X16MetalCircle...».

## Qué hace

- **Menú** con F12 (o Start+Select en un mando), en inglés y español (arranca en inglés: se cambia en System, «Language»), por páginas: Inicio, Discos, Máquina, Imagen, Mandos, Red, Tarjetas y Sistema. Se abre en la página donde se cerró, los ajustes se guardan según se cambian y los que piden reiniciar llevan una marca. El X16 se para mientras está abierto, y la Pi baja al reloj mínimo.
- **El disco del X16**, que se elige en Discos:
  - una **imagen** (`.img`, FAT32, las mismas de x16-emulator), que se guarda en RAM y se va leyendo por adelantado;
  - o **la propia tarjeta de la Pi**, entera, sin imagen. El X16 no puede cambiar ni borrar los ficheros de arranque de la Pi, la ROM ni los ajustes, ni leer las contraseñas de la WiFi. La tarjeta tiene que ser FAT32 con tabla de particiones MBR.
- **Máquina**: hasta 2 MB de RAM por bancos, 65C02 o 65C816, cartuchos `.crt` (con su NVRAM) y `.bin` (como el `-cartbin` de x16-emulator), el reloj con la suya y la interrupción del YM2151.
- **Programas**: ficheros `.prg` cargados desde el menú, y carga rápida desde BASIC.
- **Imagen**: 640×480 a 60 Hz (4:3 o 16:9), o los modos de tele y de monitor hasta 1080p, con la imagen nítida, suave o muy suave, píxeles iguales y líneas de barrido. Si el modo nuevo no se ve, a los 15 segundos vuelve solo el de antes. El X16 puede seguir el refresco de la pantalla (hasta un 0,8 % más rápido) para que el movimiento sea suave, o ir a su velocidad exacta.
- **Sonido** por HDMI (como viene) o por la salida de 3,5 mm (la Pi 5 no tiene), con volumen.
- **Teclado, ratón y cuatro mandos USB**, cada uno en el puerto que elijas, con prueba y asignación de botones. En el Logitech K400 Plus, F1-F12 pueden ir sin la tecla Fn (página Máquina).
- **Red** por cable o WiFi de 2,4 GHz: pone en hora el X16 y tiene una **página web** (`http://x16metalcircle.local/`, o la dirección que sale en el menú):
  - **ficheros**: subir (con lo que lleva y lo que falta, o arrastrándolos), bajar, renombrar, copiar, mover, sustituir y borrar, crear carpetas y editar textos. Al pulsar un `.img`, un `.prg` o un cartucho se abre en el X16;
  - **configuración**: las opciones del menú, y reiniciar o apagar la Pi;
  - **registro** (apagado de fábrica): lo que apunta el emulador y una prueba de velocidad de la red.
  - Los ficheros que necesita la Pi están ocultos y protegidos, y los que tienen contraseñas ni se ven ni se bajan. Lo que deja hacer la web se elige en la página Red.
  - **No tiene contraseña hasta que se la pongas** (página Red): cualquiera de tu red puede usarla. Va por HTTP sin cifrar: no la abras a internet.
- **Actualización desde GitHub** (página Sistema): busca la última versión publicada aquí, la descarga por HTTPS comprobando que es GitHub, revisa el paquete entero y copia solo lo que cambia. Tus ajustes, la ROM, los discos y los programas no se tocan; si `config.txt` o `excluir.txt` traen cambios, el nuevo queda al lado como `.nuevo`. También puede buscar sola al arrancar (apagado de fábrica) y volver a la versión anterior.
- **Tarjeta MIDI** (en $9F60): con un sintetizador General MIDI dentro del emulador (vale cualquier fichero `.sf2`), un aparato MIDI por USB, o GPIO14 (pin 8) a 31250 baudios.
- **Tarjeta serie y de red** (en $9FE0): un módem con órdenes AT por la red de la Pi (`ATDT"direccion:puerto"`, `+++`, `ATH`; `ATA6400` espera llamadas en ese puerto) y un puerto RS-232 con un adaptador serie USB. `x16/TERM.PRG` es un terminal mínimo para probarlo.
- **Menos calor**: el reloj de la Pi va solo a lo que pide el programa, con un límite de temperatura. `x16/temp.csv` apunta temperatura, reloj y carga, y el segundo exacto de cada hueco del sonido (apagado de fábrica: se enciende en Sistema).

## Instalar

1. Consigue los ficheros de la tarjeta: de [Releases](../../releases) cuando haya una, de la última compilación en [Actions](../../actions) («Artifacts»; hay que entrar en GitHub con una cuenta), o compílalos (más abajo).
2. Cópialos a una tarjeta FAT32.
3. Copia la **ROM del X16** como `x16/rom.bin`. **No va incluida**: es el `rom.bin` que viene con [las versiones de x16-emulator](https://github.com/X16Community/x16-emulator/releases) (probado con la R49).
4. Copia tus imágenes de disco y programas donde quieras de la tarjeta, y elígelos con F12.

En la Pi 4 y la Pi 5, usa el HDMI que está junto a la alimentación. En la Pi 5, el sonido solo sale por ahí.

| Placa | Fichero |
|---|---|
| Pi 3, 3B+, Zero 2 W | `kernel8.img` |
| Pi 4, 400 | `kernel8-rpi4.img` |
| Pi 5, 500 | `kernel_2712.img` |

La misma tarjeta sirve para todas.

Si se para al arrancar, puede ser la red: pon en la tarjeta un fichero `x16/x16.cfg` con una sola línea, `net_mode=0`, y cuéntanoslo.

```
x16/rom.bin          la ROM del X16 (la pones tú)
x16/gm.sf2           sonidos del sintetizador MIDI
x16/TERM.PRG         terminal mínimo para el módem
x16/x16.cfg          ajustes (los escribe el emulador)
x16/nvram.bin        memoria del reloj del X16
x16/temp.csv         registro de temperatura
excluir.txt          ficheros que no se enseñan en el menú ni en la web
certs/               certificados para comprobar que es GitHub
update/              paquetes de la versión instalada y la anterior
firmware/            firmware del chip WiFi de la Pi
wpa_supplicant.conf  tus redes WiFi (las escribe el menú)
x16/wifi.txt         si la WiFi no conecta: qué ha pasado (sin contraseñas)
```

## Compilar

Con GCC para `aarch64-none-elf` (del 13 al 15), git, make y conexión a internet la primera vez:

```
./build.sh        # Pi 3, Pi 4 y Pi 5
./build.sh 4      # solo la Pi 4
```

Descarga circle-stdlib v21 y el firmware de la Pi, lo compila todo y deja la tarjeta en `sdcard/`. Si hay un `roms/rom.bin`, queda dentro del kernel: ese kernel no lo compartas.

`tests/host/run_tests.sh` pasa las pruebas en un PC: la caché del disco, los dibujantes, el reloj, la sincronización con la pantalla, el camino rápido del procesador, los UART de las tarjetas, la protección de la tarjeta de la Pi y la instalación de actualizaciones. `tests/net/update_server.py` hace de GitHub para probarlas en QEMU. `tests/net/web_test.py` prueba la página web de un emulador en marcha.

## Cómo funciona

| Núcleo | Trabajo |
|---|---|
| 0 | USB, menú, tarjeta SD, red y salida de sonido |
| 1 | el X16: procesador y chips |
| 2 | el dibujo: repite lo que el X16 le manda a VERA y dibuja cinco de cada ocho bandas de líneas |
| 3 | el dibujo de las otras tres, y el sonido |

Más en [`docs/PORTING.md`](docs/PORTING.md) (en inglés), con los cambios respecto a x16-emulator. Notas de trabajo: [`PROGRESO.md`](PROGRESO.md).

## Lo que falta

- No están portados de x16-emulator: depurador, captura en GIF y WAV, sistema de ficheros del anfitrión y capturas de pantalla.
- La entrada MIDI funciona solo con un aparato USB.
- Los modos entrelazado y NTSC de VERA están poco probados.
- El modo HDMI, la red, la salida de sonido y el tamaño de la caché del disco cambian al reiniciar la Pi (el menú lo avisa).

## Asistencia de IA y recursos

Partes de este emulador se han desarrollado con la ayuda de Claude (Anthropic), usado para código, pruebas, depuración y documentación. El acceso a Claude lo ha proporcionado Advanced Computer Trading, S.L. (actsl.com), que también autoriza la publicación de este trabajo bajo la licencia indicada abajo. Decisiones de diseño y revisión final: Shaeon (Carlos Palmero). Pruebas en hardware real: Fernando Mosquera y jakebullet70 (Raspberry Pi 4).

## Licencia

Copyright (C) 2026 Fernando Mosquera y Shaeon (Carlos Palmero).

Este programa es software libre: puede redistribuirse y/o modificarse bajo los términos de la **Licencia Pública General de GNU** publicada por la Free Software Foundation, ya sea la **versión 3** de la Licencia o (a su elección) cualquier versión posterior. Ver [LICENSE](LICENSE).

El código de terceros conserva sus avisos de copyright y sus licencias:

- x16-emulator: BSD de 2 cláusulas ([`x16core/LICENSE.x16emu`](x16core/LICENSE.x16emu)).
- ymfm: BSD de 3 cláusulas ([`x16core/ymfm/LICENSE`](x16core/ymfm/LICENSE)).
- TinySoundFont: MIT ([`x16core/tsf/LICENSE`](x16core/tsf/LICENSE)).
- Mbed TLS: Apache 2.0 o GPL v2 o posterior ([`third_party/mbedtls/LICENSE`](third_party/mbedtls/LICENSE)). Los certificados raíz (`boot/certs/cacert.pem`) son los de Mozilla: MPL 2.0.
- Circle: GPL v3; wpa_supplicant: BSD (los descarga `build.sh`).
- TimGM6mb (`extras/gm.sf2`): GPL v2 ([`extras/gm.sf2-LICENSE.txt`](extras/gm.sf2-LICENSE.txt)).

El firmware de la Raspberry Pi y el de la WiFi los descarga `build.sh`, no son software libre y conservan sus licencias. La ROM del X16 no va incluida y es de sus autores.

## Aviso legal

Este proyecto se ofrece **"tal cual", sin garantía de ningún tipo**, expresa o implícita, incluidas, entre otras, las garantías de comerciabilidad y de idoneidad para un fin determinado. En ningún caso los autores o colaboradores serán responsables de ninguna reclamación, daño u otra responsabilidad derivada del uso de este software, del hardware en que funciona o de cualquier equipo conectado (incluido lo que se conecte a los pines GPIO). Úsalo bajo tu propia responsabilidad.

Commander X16 y Raspberry Pi son marcas de sus respectivos propietarios. Este proyecto no está afiliado a ellos ni cuenta con su respaldo.
