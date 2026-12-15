# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Progetto

Radiosveglia per la scheda WT32-SC01-PLUS (ESP32-S3, display 480x320 ST7796, touch FT5x06). Firmware in C con ESP-IDF 6.1 e UI in LVGL 9. Funzioni previste: web radio in streaming, MP3 da microSD, sveglie, lista radio gestibile da una pagina web servita dalla scheda (selezione dal display). Specifiche hardware e pin: `docs/WT32-SC01-PLUS_DOCUMENTATION_EN.md` (è la documentazione di un altro progetto PlatformIO/Arduino sulla stessa scheda, usata solo come riferimento per i pin).

## Comandi

ESP-IDF è in `C:\esp\v6.1\esp-idf`; in PowerShell attivare l'ambiente con:

```
. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1
```

Poi: `idf.py set-target esp32s3` (una volta), `idf.py build`, `idf.py -p COM5 flash monitor` (la scheda è su COM5). La prima build è lenta (oltre 10 minuti).

## Architettura

- `main/` contiene solo `app_main`, che inizializza i moduli e costruisce la UI.
- `components/board/` incapsula tutto l'hardware della scheda (pin in `board.h`): bus i80 8-bit + ST7796, touch FT5x06 su I2C, backlight LEDC, e l'aggancio a LVGL tramite `esp_lvgl_port`. I pin I2S (BCLK 36, LRC 35, DOUT 37) e SD (SPI: CS 41, CLK 39, MOSI 40, MISO 38) sono già definiti ma non ancora usati.
- Qualsiasi chiamata LVGL fuori dal task LVGL va racchiusa in `lvgl_port_lock(0)` / `lvgl_port_unlock()`.
- L'encoder rotativo e' stato tolto: GPIO14 (J5 pin 7) e' l'uscita riscaldamento (rele' tramite transistor), GPIO13 e' libero, GPIO21 resta un pulsante per il reset del WiFi. La PSRAM è quad (modulo 16MB/2MB): non usare la modalità octal, che occuperebbe i GPIO 35-37 usati dall'I2S.
- Le dipendenze del registry sono dichiarate nei `idf_component.yml` dei singoli componenti. `managed_components/`, `build/` e `sdkconfig` non sono versionati; i default stanno in `sdkconfig.defaults` (flash 16MB, PSRAM quad, partizioni custom in `partitions.csv`).
- Scelta di progetto: si usa un componente `board` proprio sopra i driver ufficiali Espressif invece del BSP `espp/smartpanlee-sc01-plus` (C++, con molte dipendenze).

## Memoria e prestazioni (misurate sulla scheda)

- LVGL usa un allocatore proprio su PSRAM (`components/ui/lv_mem_psram.c`, `CONFIG_LV_USE_CUSTOM_MALLOC`): oggetti, stili e testi non occupano la RAM interna (143 KB liberi all'avvio, minimo storico ~70 KB). Prima, con `CLIB_MALLOC`, le allocazioni sotto i 4 KB finivano in RAM interna e 96 oggetti per le barre del termostato la esaurivano: le barre sono disegnate da un solo oggetto (`bars_draw_cb`). I buffer di disegno restano da 40 righe in RAM interna. I valori qui sotto sono antecedenti a questa modifica.
- La RAM interna e' il vincolo: con i buffer di disegno da 40 righe (2 x 38 KB, `board.c`, DMA in RAM interna) e uno stream attivo il minimo storico scendeva a 1,7 KB. Per questo si e' spostato in PSRAM tutto quello che la tollera. Controllare dal vivo con `GET /api/info` (`free_internal`, `min_free_internal`, `largest_internal`, `free_psram`): a riposo ~67 KB liberi e minimo storico ~40 KB.
- In PSRAM (`sdkconfig.defaults`): memoria di LVGL (`CONFIG_LV_USE_CLIB_MALLOC`; con il pool interno da 64 KB la grafica si bloccava sul testo ingrandito), buffer WiFi/LWIP (`SPIRAM_TRY_ALLOCATE_WIFI_LWIP`), dati statici di WiFi/lwip e vettori marcati `EXT_RAM_BSS_ATTR` (`SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`), buffer TLS (`MBEDTLS_EXTERNAL_MEM_ALLOC`), allocazioni sopra 4 KB (`SPIRAM_MALLOC_ALWAYSINTERNAL=4096`) e gli stack dei task audio (`xTaskCreateWithCaps(..., MALLOC_CAP_SPIRAM)`, da terminare con `vTaskDeleteWithCaps(NULL)`). Mai mettere in PSRAM lo stack di task che scrivono su NVS o sulla flash (LVGL, httpd, alarms, esp_timer): crasherebbero.
- Compilazione `-O2` (`COMPILER_OPTIMIZATION_PERF`), CPU a 240 MHz, flash 80 MHz DIO, PSRAM 40 MHz quad. Con `-O2` va il disegno; l'opzione `-O2` richiede che gli `snprintf` su buffer fissi abbiano lunghezza massima dimostrabile (`-Werror=format-truncation`, vedi `media.c`).
- Fluidita': il collo di bottiglia e' il disegno di LVGL sulla CPU, non l'invio al display (~3 ms a fotogramma) ne' la dimensione/posizione dei buffer. Un fotogramma costa 40-50 ms senza stream e 55-80 ms con lo stream attivo (decoder e WiFi contendono memoria e cache; separare i core non ha aiutato); la Home pesa di piu' per l'ora ingrandita con `transform_scale`. Per questo il cambio pagina e' secco, senza transizioni. Provate e senza effetto misurabile: ombre del tema, transizione OVER, cache dei cerchi, ottimizzazioni WiFi in IRAM, buffer di disegno in PSRAM (la libreria `esp_lvgl_port` per LVGL 9 non ha il buffer di appoggio `trans_size` e il driver i80 pretende indirizzi e dimensioni allineati alla cache).
- Idee non provate: flash in QIO (richiede reflash del bootloader via cavo), PSRAM a 80 MHz, cache istruzioni da 32 KB (costa 16 KB di RAM interna), carattere grande generato al posto dell'ora trasformata.
- Diagnosi: `ui_idle.c` logga ingresso/uscita dall'inattivita', cambi di luminosita' ; un log periodico di stato (battito) serve a capire se la grafica e' bloccata e conviene rimetterlo per diagnosticare. Aprire la seriale con pyserial resetta la scheda; per leggere in modo affidabile salvare su file e riconnettersi se la porta cade. Per le misure: confrontare sempre stesse condizioni (con/senza stream) e ripetere.

## Funzioni pianificate

- **Luminosità automatica:** ora di inizio e fine abbassamento configurabili (anche a cavallo della mezzanotte), con valori in NVS e modificabili dalla pagina impostazioni.

- **Modalita' inattivita' (da fare):** se non si tocca nulla per un tempo configurabile in minuti, lo schermo mostra solo l'ora in grande, la data e, in piccolo, la prossima sveglia. Il tempo va tra le impostazioni (NVS, modificabile anche da web). Da decidere: cosa deve svegliare lo schermo (tocco, sveglia che suona) e se abbassare anche la luminosita'.

## Sensore BME280

I2C su GPIO 12 (SDA) e 11 (SCL), bus dedicato (`I2C_NUM_0`; il touch usa `I2C_NUM_1`), componente `components/bme280`, lettura ogni 5 s da un task a priorita' 1. Il printf di LVGL non supporta `%f`: i decimali si stampano come interi. Schema di collegamento in `docs/wiring.svg` (generato da `tools/gen_wiring_svg.py`); il 3,3 V del sensore arriva dal connettore di debug J3 pin 2, perche' J5 non ha il 3V3.

## Cronotermostato

Componente `components/thermostat` (logica, calendario, NVS namespace "thermo"), pagina `ui_thermo.c` (principale, Calendario, Impostazioni) e sezione "Termostato" in `index.html`. Selettore 1 (Off/Settimanale/On=livello Alta) e selettore 2 con priorita' (Disattiva/P1/P2/Manuale); P1 e P2 si disattivano a mezzanotte, Manuale dopo `fixed_minutes` (0 = mai). Il setpoint si ricalcola al cambio di mezz'ora o di selettore ed e' modificabile a mano. Isteresi, tempo minimo acceso/spento (`min_cycle`, minuti) e correzione sonda sono impostabili. Con entrambi i selettori su Off/Disattiva l'uscita e' spenta (niente antigelo). Senza misure valide (sonda assente, o ferma da 5 minuti) l'uscita si spegne, tranne in Sempre acceso e Manuale, che chiedono calore senza limite di temperatura. L'uscita e' GPIO14 attivo alto (predefinito; `heat_gpio` -1 la disattiva) verso un 2N2222 e un rele' a 5 V con contatto pulito sui morsetti TA della caldaia (22 V AC); lo stesso stato e' `heating` in `GET /api/thermo`. Una configurazione gia' salvata con -1 resta disattivata finche' non si imposta 14. Il blob di configurazione ha una versione precedente di 14 byte, ancora accettata al caricamento.

## Piu' pannelli

`components/thermostat/panels.c`: le schede sulla stessa rete si scambiano in UDP (porta 47814, broadcast piu' unicast ai noti, ogni secondo e a ogni cambio) id, richiesta di calore e lo stato attivo/disattivo di tutti i pannelli (versionato: vince la versione piu' alta, a parita' disattivato). Ogni pannello ha il suo programma; l'uscita GPIO14 di tutti e' l'OR delle richieste dei pannelli attivi (il rele' e' collegato a uno solo). Un pannello non sentito per 15 s non conta. Id 1-4 in NVS (namespace "panels"), impostabile da display e web; il nome mDNS e' `sveglia.local` per l'id 1, `sveglia-N.local` per gli altri (dal riavvio). Il protocollo non ha autenticazione, come l'API web.

## Nome in rete e MQTT

`components/remote`: nome del dispositivo (mDNS, DHCP, topic; predefinito `sveglia`/`sveglia-N`) e client MQTT (`espressif/mqtt`, tolto da ESP-IDF 6), configurati da web (`GET/POST /api/device`, NVS "remote"; la password non si rilegge). Topic `<prefisso>/<nome>/{status,temperature,humidity,pressure,setpoint,mode,program,heating,demand,action,panel1,panel2}` retained (prefisso da web, predefinito `sveglia`); a ogni connessione si pubblica l'MQTT Discovery sotto `homeassistant/` (climate, sensori, riscaldamento, programma; identificativo dal MAC); comandi `setpoint/set`, `mode/set` (off/heat/auto), `program/set`, `panel1/set`, `panel2/set` (ON/OFF, attiva il pannello); i comandi retained sono ignorati. File di esempio openHAB in `docs/openhab/`.

Il BME280 non viene mai abbandonato: se manca o le letture falliscono, il task lo ricollega ogni 5 s.

## Data e ora manuali

Senza internet l'ora si imposta dalle Impostazioni sul display o dal web (`GET/POST /api/time`, `net_set_time()`). Non c'e' batteria tampone: si perde allo spegnimento; con la connessione l'NTP la sovrascrive.

## OTA

Due slot app (`ota_0`/`ota_1`, 3 MB ciascuno) con rollback attivo. Si aggiorna dalla pagina web (sezione Firmware) o con `curl -X POST -H "X-OTA-Password: <pw>" --data-binary @build/sveglia_esp.bin http://<ip>/api/ota`. La password e' `CONFIG_SVEGLIA_OTA_PASSWORD` (default `sveglia`, da cambiare con menuconfig; viaggia in chiaro su HTTP). Il server rifiuta file che non siano un firmware di questo progetto (controllo del nome progetto nell'app descriptor). `main/main.c` conferma l'immagine dopo 15 s di funzionamento (`esp_ota_mark_app_valid_cancel_rollback`), altrimenti il bootloader torna alla versione precedente. La versione mostrata e' `PROJECT_VER` nel `CMakeLists.txt` radice: va incrementata a ogni rilascio. Provato su hardware: 0.1.0 (ota_0) -> 0.1.1 (ota_1) via WiFi; il ramo di rollback in caso di crash non e' stato provato.

## WiFi

Provisioning con SoftAP (`espressif/network_provisioning`, app "ESP SoftAP Prov", rete `SVEGLIA_xxxxxx`, sicurezza 1, PoP in `CONFIG_SVEGLIA_PROV_POP`). Il reset del WiFi avviene solo tenendo premuto il pulsante su GPIO21 per 3 s entro 20 s dall'accensione (`main/main.c`, `net_reset_provisioning()`).

## Requisiti UI (da rispettare nelle schermate LVGL)

- Tema scuro con sfondo nero, su tutte le pagine. Niente barre di scorrimento (`LV_SCROLLBAR_MODE_OFF`, pagine non scrollabili), tranne nelle due pagine di impostazioni (generali e termostato), dove le righe scorrono in verticale in un contenitore con barra.
- Pagina principale: solo ora, informazioni radio (stazione/stato), abilitazione radio e LED, volume, e i richiami alle altre pagine.
- Pagine: Home, Radio, LED, Sveglie, Timer (cronometro a sinistra, conto alla rovescia a destra), Termostato (con Calendario e Impostazioni), Impostazioni (inattivita' e luminosita' ridotta). Home e inattivita' mostrano i valori del BME280 e, se attivi, i conteggi del Timer. Barra di richiamo in basso su tutte, con icone (Material Icons generate da `tools/gen_icons.py`, A8 colorate con `image_recolor`); quella della pagina corrente e' verde. Swipe a destra/sinistra tra le pagine, con cambio secco (nessuna transizione). Sulle pagine del termostato l'inattivita' non cambia pagina ma abbassa la luminosita' nella fascia oraria. La pagina di inattivita' e quella di sveglia in corso non hanno barra ne' swipe; la modifica di una sveglia ha la barra ma non lo swipe.

## Da verificare su hardware

Orientamento del display (`swap_xy`/`mirror`), inversione colori e flag `swap_xy`/`mirror` del touch in `board.c` sono valori iniziali non ancora provati sulla scheda.
