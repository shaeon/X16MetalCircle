# X16MetalCircle (antes x16metal): progreso y pendientes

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

## Prueba 3 (en marcha, 22/12/2026)
Encargo: menú nuevo, elegir imagen o la tarjeta de la Pi como disco, red (cable, WiFi, hora, web),
tarjeta MIDI y tarjeta de red del X16. Un commit por bloque. Para retomar: `git log` y esta lista.
- [x] A. Bibliotecas: Circle con WLAN + wpa_supplicant (tools/circle/patch_circle.sh, lo de ZXMetalCircle), FatFs en UTF-8
- [x] B. (probado en QEMU: páginas, 2 MB, 65C816, líneas, cartucho con NVRAM) Menú nuevo por páginas (español/inglés), reloj y NVRAM, cartuchos, 65C816, 4 mandos, IRQ del YM2151, barrido, volumen, prueba de mandos
- [x] C. (QEMU: DIR, SAVE, borrar un protegido da error; prueba en el PC atacando una tarjeta) La tarjeta de la Pi como disco del X16 (src/rawcard.*), protegiendo el arranque
- [x] D. (QEMU: web entera con tests/net/web_test.py, NTP; la WiFi solo se puede probar en una Pi) Red de la Pi: src/network.*, web, hora por NTP
- [x] E. (ROBOTSMIDI suena en el PC con los dos UART; USB y GPIO14 sin probar) MIDI: UART doble (x16core/uart.*), sintetizador (TinySoundFont), salida USB y GPIO14
- [x] F. (QEMU: llamar, +++, recibir una llamada, con tools/term/TERM.PRG) Tarjeta de red del X16: UART en $9FE0 + módem tipo Zimodem (src/modem.*)
- [x] G. Pruebas, tarjeta SD y fuentes de la prueba 3 (entregada el 23/12/2026)

Los nombres definitivos: src/cardguard.c, src/net/ (network, web, modem), src/uart16550.c, src/midicard.c, src/serialcard.c.

Coste de la máquina en el PC con Planet X16: 1,26-1,29 ms por cuadro la prueba 2, 1,30-1,32 la 3.
QEMU no emula el Ethernet de la Pi 4: con la red encendida se para ahí con una excepción (0xFD580000). Con la red apagada arranca.

Falta que Fernando pruebe (no se puede probar sin placas):
- lo pendiente de la prueba 2: Second Reality entera y temp.csv; Pi 4.
- WiFi y cable, web, hora; MIDI por USB y GPIO14; adaptador serie USB; sonido y temperatura de esta versión.
Ideas sin hacer: entrada MIDI por GPIO, capturas de pantalla, depurador, acelerar el 65C02 y el PSG.

## 23/12/2026: Fernando ve aún algo raro en la chica del caballo (los créditos, arreglados)
- Cuadros 30280-30325 (la caída): la imagen sale partida. Lo hace la demo: copia el búfer a la pantalla visible de
  abajo arriba, a 30 por segundo y en unos 1,5 cuadros, y se cruza con el barrido. Con BATCH_MAX = 1 (paso a paso)
  el corte sale en la misma línea (2-4 de diferencia), así que no es de los atajos del emulador.
- Los escalones de los bordes son el efecto gelatina. Coste: más que la media, menos que la cara girando (18800-20400).

## Prueba 4 (23/12/2026): los cortes son del sonido, no de la imagen
- La demo, bien: la cola PCM de VERA se comporta igual paso a paso. Silencio natural en los cuadros 30690-30840.
- El caballo era la escena con más mensajes en el diario de VERA (30.000 por cuadro; las olas 27.700).
  Ahora VJ_WRITE lleva dentro los relojes y las lecturas anteriores: 7.400 y 3.800. Diario de 8 MB a 512 KB.
  Imagen y sonido de 37.000 cuadros con la misma huella. Coste de la máquina en el PC en esa escena: -10 a -15 %.
- Reloj: machine_is_late() lo sube en unos 20 ms (antes hasta 200, con 30 ms de sonido guardado). En la simulación quita los
  huecos del cuadro 7200; en el caballo no salían huecos, así que falta confirmarlo en la Pi.
- Búfer de sonido de 63 a 85 ms (unos 10 ms más de retardo). temp.csv: línea "# segundo: sound gaps" por cada hueco.
- Si sigue: mirar esas líneas (si la máquina pasa del 100 % a 1200 MHz, hay que acelerar el 65C02; si no, es otra cosa).

## Prueba 5 (23/12/2026)
- Fernando: la prueba 4 va mejor. Falta su temp.csv.
- Sistema > Acerca de x16metal (src/about.h, español e inglés), con maqueta aprobada y RetroWiki añadido.

## Versión 1.0 (23/12/2026): nombre nuevo y lo que pidió Shaeon al probar la 5
El proyecto pasa a llamarse X16MetalCircle. De fábrica sigue en 640x480.
- [x] Menú: fecha y hora en la cabecera, el cursor sube a las pestañas, raya entre opciones e información, versión y red en
      Inicio, temp.csv en «no», apagar la Pi. Con el menú abierto, el reloj va al mínimo.
- [x] Imagen: modo HDMI con aviso de 15 s (x16/hdmi.txt), nitidez y píxeles iguales, en config.txt (src/configtxt.cpp).
- [x] Web de ZXMetalCircle (rama dev, d130e72): ficheros, editor, configuración (con las opciones del menú, CX16Menu::PageOptions),
      registro, prueba de velocidad, reiniciar y apagar. Sin depurador ni ZXDB. Lo que se pide desde la web lo hace el bucle
      principal (CKernel::WebRequest). Los textos en inglés, en src/net/webtext.cpp.
- [x] excluir.txt (src/exclusions.*): ficheros que no se enseñan en el menú ni en la web.
- [x] Los que tienen contraseñas (wpa_supplicant.conf, x16.cfg) no salen de ninguna manera, tampoco por su nombre corto de la FAT.
- [x] Red de dev: ventana de TCP, medidas con señal, enlace, canal y paquetes repetidos, prueba de velocidad.
- [x] Actualización desde las releases (src/update/, de ZXMetalCircle; pantalla ScrUpdate en menu.cpp). El zip de la release se llama
      X16MetalCircle-<versión>-sd.zip y la versión sale de src/version.h (el workflow comprueba que coincide con la etiqueta).
      Sin certificados válidos no se instala nada. Probada en QEMU con tests/net/update_server.py: instalación completa, certificado
      falso, paquete dañado e instalación cortada. Con el GitHub de verdad, cuando haya una release.
- Arranca en inglés la primera vez (lo propuso Fernando); quien ya tiene x16.cfg conserva su idioma.
- VERA: 48.0.1, la última de vera-module (24223b2). Opciones de x16-emulator para la 1.1: carpeta como disco (HostFS), pegar texto y
  cargar BASIC en texto, NMI, captura de pantalla, salida de los programas en el registro.
- Probado en QEMU con tests/net/web_test.py; la imagen en 720p/1080p, la señal de la WiFi y apagar, solo en una placa.
- La Pi 4 de QEMU 9.2.4 no monta la tarjeta con ninguna versión desde la prueba 3: solo compilada, falta probarla en una placa.
- El QEMU 8 con red no refresca la pantalla (ni el menú con F12): para verla, el 9.2.4 sin red.

## Publicación en github.com/shaeon/X16MetalCircle
- README.md (inglés), README_es.md, LICENSE, LEEME.txt y .github/workflows/build.yml. La ROM no se publica.
- Falta: el visto bueno a la tarjeta de la 1.0, conectar GitHub, crear el repositorio vacío y subir main con la etiqueta v1.0.

## 1.0.1 (23/12/2026)
- Fallo en una Pi 3 real: 1080p con "Pixeles iguales" (int_scale=1) = rayas verticales y no arranca. Con int_scale=0 va (confirmado por Shaeon).
- La memoria de imagen pedia 2580 lineas (640x480 pide 2400). Quitada la pagina propia del menu: 2070. Shaeon: "ya va bien" (23/12).
- Se comprueba lo que da el firmware; si no llega, 640x480 ampliado por la GPU.
- Al cambiar de modo HDMI: SD:/x16/boot.txt con los pasos del arranque; intento 1 como se eligio, 2 sin pixeles iguales, luego el modo de antes.
- x16.cfg: el relleno hasta 4 KB es una linea de espacios, no miles de saltos de linea.
- Las versiones con sufijo ("1.0.1 test", "1.0.1-prueba3") cuentan como anteriores a la definitiva al buscar actualizacion.
- Falta: 720p con pixeles iguales en la Pi (pide 2520 lineas).
- Menu: se abre con el cursor en los nombres de las paginas y, despues, donde se cerro. Izquierda/derecha sobre una accion ya no cambian de pagina.
- Los ajustes se guardan un segundo despues de la ultima tecla (antes, al cerrar el menu). Los que piden reiniciar llevan * y hay aviso al pie (Pending()).
- La marca de "se ve bien?" (hdmi.txt: modo, intentos, pixeles iguales de antes) se escribe al guardar: vale tambien si se desenchufa, y al cambiar solo pixeles iguales.
- K400 Plus: F1-F12 sin Fn (k400_fn, pagina Maquina), src/logitech.cpp, pasado de ZXMetalCircle. Sin probar con el teclado.
- WiFi: calidad de la senal (buena > -60, regular >= -70, mala) como en ZXMetalCircle, en la lista y en Red cuando se esta conectado. Sin probar con WiFi de verdad.
- Pendiente de decidir: 4:3 / 16:9 en 1080p y 720p, para la 1.1 (en 16:9 no caben pixeles iguales).
- Sonido por HDMI de fabrica (hdmi_audio=1). Quien tenga ya x16.cfg conserva lo suyo.

## 1.0.2 (23/12/2026): Second Reality va a tirones y calienta la Pi de Shaeon
- Video suyo (1.0.1, 1080p con pixeles iguales, reloj al maximo, limite 75): 9 cuadros/s bajando a 5 en la bola (cuadros 9820-9930),
  75 C y 800 MHz. Subiendo el limite a 80 va "mas estable". La causa no esta confirmada: falta su temp.csv.
- El nucleo lleva el mismo ritmo que x16-emulator (comparadas las lecturas de la tarjeta, 340 s de demo).
- Coste del nucleo de la maquina: con musica, el 60 % es sonido (YM2151 37 %, mezcla 12 %, PSG 11 %).
- Hecho: YM (paso de fase con PM), PSG, mezcla y audio_step, con la misma huella de imagen y sonido en 15.000 cuadros: 3-7 % menos en el PC.
- Hecho: VJ_DROP: si los dibujantes van mas de dos cuadros por detras, el siguiente no se dibuja y el X16 no se frena.
- Hecho: el reloj vuelve a subir a 3 grados del limite (antes 5); limite de fabrica 80. El HID++ del K400 solo se lee con la opcion puesta.
- temp.csv: no dibujados, vueltas del nucleo 0, la mas larga, ms en vueltas de mas de 5 ms, red y modo HDMI.
- temp.csv de Fernando (prueba 1, Pi 3): el nucleo 1 llega al 99-106 % a 1200 MHz en los segundos 518-525, con cortes de sonido;
  nucleo 0, red y dibujantes van sobrados. Esa es la escena de referencia.
- Plan de cuatro pasos (pedido por Shaeon), los cuatro hechos. Medido en el PC, cuadros 5000-14000, ms por cuadro:
  1.0.1: maquina 0,735, dibujantes 0,571 y 0,553. Prueba 2: maquina 0,29, dibujantes 0,20 y 0,37 (el segundo, con el sonido dentro).
  1. Dibujar menos: las lineas dobles se copian, solo las columnas que se ven, tiles de una vez.
  2. El sonido lo hace el nucleo 3 (sound_model.c: lo que un programa puede leer se queda en el 1). Bandas 5:3.
  3. Nucleo 1: camino rapido del 65C02 (tools/cpu/gen_fast.py -> x16core/cpu_fast.inc; tests/host/test_cpu.c lo compara con step6502)
     y los aparatos avanzan solo cuando puede pasar algo (plan_batch en machine.c). Con -DBATCH_TEST da un paso por instruccion:
     misma imagen y mismo sonido en 22.000 cuadros de la demo. De paso: el temporizador 1 de la VIA contaba dos veces unos relojes
     (fallo de x16-emulator), y "efectos a mitad de linea" es ahora exacto.
  4. Copia a la pantalla: en vez de DMA, la memoria de la pantalla pasa a "write combining" (src/fbmem.c). fb_fast=0 en x16.cfg lo quita.
     La cabecera de temp.csv dice cuanto tarda un cuadro antes y despues; columnas copy0 y copy1. FALTA MEDIRLO EN UNA PI DE VERDAD
     (en QEMU la Pi 4 no llega a la pantalla, asi que ahi no esta probado).
- 24/12/2026: a Shaeon le va bien la prueba 2. Juntado en main como 1.0.2. Falta el temp.csv de una Pi con la medida de la copia, y la Pi 4.
- La release 1.0.1 no llego a publicarse (24/12/2026, visto desde fuera): la 1.0.2 lleva tambien sus cambios.

## Pi 5 (rama pi5, 24/12/2026): prueba 1 de la 1.0.3, SIN PROBAR EN PLACA
- kernel_2712.img (build.sh 5). Su firmware no cambia de pagina ni amplia la imagen: lo hace el HVS (src/pi5plane.cpp y src/kms, de ZXMetalCircle/BMC64),
  con cuatro paginas de 640x480 en RAM normal (los dibujantes limpian la cache, fb_publish). Si no se puede: una pagina, 1:1 en el centro.
- Menu, Imagen: nitidez, pixeles iguales y 4:3/16:9 se aplican al momento en la Pi 5, con cualquier modo HDMI (CX16Display::SetPicture).
- Sonido: solo por el HDMI 0. El CTS que pone Circle no vale: se calcula con los totales del modo y el refresco medido (src/pi5sound.cpp).
- WiFi: mismo firmware 43455 con los nombres de la Pi 5. MIDI por GPIO14: UART 0 (el de por defecto es el conector de depuracion).
- Para ver que pasa: x16/boot.txt (cada arranque) y x16/log.txt (a los 15 s).
- Por saber: si el firmware hace caso a hdmi_group/hdmi_mode; varios nucleos con este emulador en la Pi 5; relojes y temperatura.
- 24/12/2026, prueba 2 de la 1.0.3 (temp.csv y videos de Shaeon, Pi 3B+, con la prueba 1: la demo va mucho mejor):
  - Chasquidos: cortes de 1 a 12 cada 10 s, sin cuadros tarde. El nucleo 3 esperaba el cambio de pagina (nucleo 0 ocupado 20-30 ms) con el sonido
    parado. Ahora el sonido tiene su cola (x16core/sound_queue.c) y se atiende tambien mientras se dibuja o se espera. Reproducido y arreglado en el PC.
  - Cursor loco: tras un error de disco, CMDR-DOS hace parpadear la luz, y la carga rapida se encendia y apagaba con ella. Ahora pide ademas que se lean sectores.
  - La Pi 3B+ baja sola a 1200 MHz a los 60 C (0x80008 en temp.csv); se podria subir con temp_soft_limit=70 en config.txt (sin decidir).
  - Falta: Pi 5 sin probar; la 1.0.2 (sin publicar) tiene los dos fallos: pasar los arreglos a main antes de publicar.
- 24/12/2026: a Shaeon le va bien la prueba 2, tambien en una Pi 5. Junto con la 1.0.2 (que no se publica) sale como 1.0.3, con el modelo de la Pi en Inicio.
- 26/12/2026: 1.0.4 prueba 1 (rama v104, sin publicar), solo con dos arreglos de ZXMetalCircle dev a4f04d1:
  - Desenchufar el receptor Logitech Unifying con la opcion del K400: src/logitech.cpp ya no pregunta el tamano de una lectura fallida.
  - Desenchufar cualquier USB en Pi 3 y Zero 2 W: tools/circle/dwhci_zxmc_unplug.patch, que aplica build.sh.
  - Probado en QEMU con un receptor simulado (usb-redir), antes y despues. Falta: el receptor de verdad en Pi 3 y Pi 4 (Shaeon).
  - Al publicar: quitar "prueba 1", y README, README_es, LEEME.txt y notas a la 1.0.4.
  - build.sh: las opciones de FatFs se cambian antes de compilar newlib. Al reves, FIL media 568 bytes en newlib y 576 en FatFs, y todo kernel compilado
    desde cero (los zips 1.0 y 1.0.3 de GitHub) se paraba al abrir el primer fichero (io.cpp 529, "mFilename"). Las carpetas build de antes se rehacen solas.
  - tests/qemu/boot.sh: la Action arranca el kernel de la Pi 3 en QEMU, con una ROM minima propia, y falla si se para.
- 31/12/2026: rama dev (sobre v104), 1.0.4 prueba 2. Cartuchos .bin, pedidos por Fernando para GEOS-X16:
  - Como el -cartbin de x16-emulator: el fichero entra desde el banco 32 y todos los bancos, hasta el 255, son RAM (cartridge_load_bin). No se guarda nada.
  - Menu, Discos, "Cartucho (.crt, .bin)": salen todos los .bin menos x16/rom.bin y x16/nvram.bin. En la web solo se abren los que empiezan por "CX16".
  - El procesador rapido (fast6502) cubre tambien el codigo que corre desde un cartucho: con GEOS, un tercio del tiempo (medido en el PC). test_cpu.c lo comprueba.
  - Probado en el PC y en QEMU con GEOS-X16 m7i (geos128x16.bin y GEOSX16SD.img): escritorio y geoWrite. Falta en una Pi (Fernando).
- 1/1/2027: a Fernando le funciona bien la prueba 2 (GEOS-X16). Sale como 1.0.4. Sin confirmar en placa: desenchufar el receptor Logitech de verdad (Pi 3 y Pi 4).
- 2/1/2027: rama dev, 1.0.5 prueba 1, tras la issue #1 (jakebullet70, Pi 4 con la 1.0.3: todo va menos la WiFi, y una tecla mantenida no se repetia):
  - Repeticion de teclas: en el X16 la hace el propio teclado PS/2 (500 ms y 10,9 por segundo); los USB no. Ahora la hace src/input.cpp (RepeatKey), y el
    KERNAL la puede cambiar: orden $F3 por el registro $1A del SMC (x16core/smc.c). Solo la ultima tecla; no si el X16 no ha leido la anterior.
  - Al desenchufar el teclado se sueltan las teclas que estaban pulsadas.
  - De ZXMetalCircle dev: ecda5fa (un error del chip WiFi no para el emulador), 58120ba (subidas paradas al 100 %), 87d9ca2 (ZIP dañados), 22a274e (mandos 0079:0011).
  - WiFi: el estado dice si el chip no admite el pais (country=; por ejemplo UA, RU y BY no estan en su .clm_blob) o si falta. Si a los 45 s no ha conectado,
    deja x16/wifi.txt en la tarjeta (y otra vez a los 180 s), sin contraseñas. No se sabe aun por que no conecta la de jakebullet70.
  - Probado en el PC (test_keys.c, zips dañados con ASan) y en QEMU. Falta: una placa, y la WiFi en cualquiera.
