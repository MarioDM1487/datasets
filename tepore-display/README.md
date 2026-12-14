# Tepore Display — schermetto da stalla (M5Stack Core2)

Dispositivo **sempre acceso in stalla** che legge in Bluetooth i sensori HolyIoT
(gli stessi dell'app Tepore) e mostra sullo **schermo** la temperatura del
sensore **interno** (sotto coperta) e **esterno**, il **Δ** e lo **stato di
comfort** del cavallo. Non serve il telefono: funziona da solo.

> Per ora **solo display locale**. L'invio online (WiFi) arriverà come secondo
> step, riusando lo stesso "contratto dati" del gateway.

## Hardware da comprare
- **M5Stack Core2** (ESP32 con touchscreen a colori). È un'unità già pronta e
  curata esteticamente, da appoggiare/fissare in stalla. ~45–55 €.
- Un **alimentatore USB-C** (per tenerlo sempre acceso). In opzione, Core2 ha
  una piccola batteria interna per spostarlo.
- Nessun cavo verso i sensori: la lettura è **via Bluetooth**.

## Come si installa il firmware (flash da browser, senza installare nulla)
1. Da **PC** con **Chrome** o **Edge**, apri il flasher:
   **https://mariodm1487.github.io/datasets/holyiot-beacon-reader/flash.html**
2. Collega il Core2 via **USB-C**, premi **Installa Tepore Display**, scegli la
   porta (*USB Serial / CP210x*).
3. Al termine, il dispositivo si riavvia e parte Tepore.

> Il binario è aggiornato automaticamente dalla build in cloud e servito dallo
> stesso sito (`holyiot-beacon-reader/firmware/tepore-display.bin`).

> In alternativa, da riga di comando:
> `esptool.py --chip esp32 write_flash 0x0 tepore-display-merged.bin`

## Come si usa
1. Accendi i sensori e avvicinali: compaiono nella **lista** con MAC, temperatura,
   umidità e potenza del segnale.
2. Tocca **IN** sul sensore che va **sotto la coperta** (interno) e **EX** su
   quello **esterno**. La scelta resta salvata anche da spento.
3. Premi **Comfort** per vedere il pannello grande: stato (Troppo freddo →
   Ideale → Sudorazione), interno, esterno, Δ e umidità. **Azzera** per
   ricominciare l'assegnazione.

## Logica di comfort
Identica all'app (profilo cavallo, modello Δ = interno − esterno):
ideale **5–10 °C**; sotto = freddo; oltre **13 °C** (o oltre 10 °C con umidità
≥ 80 %) = rischio **sudore**. Soglie indicative, da tarare col veterinario.

## Dettagli tecnici
- Firmware **PlatformIO** (`platformio.ini`, `src/main.cpp`), board
  `m5stack-core2`, librerie **M5Unified** + **NimBLE-Arduino**.
- Decodifica HolyIoT identica all'app: manufacturer id `0xffff`; 7 byte →
  temperatura/umidità; MAC dal service data `0x180A`.
- Build automatica in cloud: `.github/workflows/display.yml` compila e pubblica
  il binario unico flashabile.

## Prossimi step (non ancora fatti)
- **Invio online via WiFi** (lo schermetto diventa anche gateway 24/7).
- Pagina di **configurazione WiFi** on-device.
- Soglie/profilo selezionabili a schermo (cavallo/cane…).
