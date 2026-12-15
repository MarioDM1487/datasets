# Tepore — Configurazione sensori in-app (KBeacon / NexBeacon)

Obiettivo: permettere a Tepore di **connettersi al sensore e configurarlo** come fa
NexBeacon Pro (niente app di terzi per il cliente). I sensori sono della famiglia
**KBeacon** (comunicazione su **Nordic UART Service**, firmware nRF Connect SDK + SMP/DFU).

## Hardware/protocollo accertato
- Device di esempio: `NEXBEACON PRO` — `EE:CD:67:F1:50:DD`.
- Servizi GATT visti con nRF Connect:
  - Nordic UART Service `6e400001-b5a3-f393-e0a9-e50e24dcca9e` → canale comandi KBeacon.
  - SMP Service `8d53dc1d-1db7-4cd3-868b-8a527460aa84` → aggiornamento firmware.
- SDK ufficiale riutilizzabile: **`com.kkmcn.kbeaconlib2:kbeaconlib2:1.3.5`** (Android);
  pod equivalente per iOS. L'app KBeaconPro ufficiale filtra i cloni, ma l'**SDK** no.
- Password di connessione del cliente: `holyiot8` (default KBeacon: 16 zeri).

## Configurazione da applicare (spec cliente)
- **Sensore temperatura + umidità ATTIVO**, incluso nel broadcast.
- **Misura e invio allineati (~ogni 2 s)** a **TX bassa**: ogni pacchetto trasmesso porta una
  lettura appena fatta (misurare meno spesso di quanto si invia ripeterebbe valori vecchi;
  la lettura del sensore HT costa pochissimo rispetto alla radio, quindi si allineano).
  - Niente "1 invio/minuto": l'app considera un sensore offline dopo ~30 s; e su **CR2032**
    la trasmissione ogni ~2 s a bassa potenza dà comunque **~1 anno** di durata (≥6 mesi
    con ampio margine). L'invio "solo quando varia" resta ottimizzazione futura.
- **Nome**: `TPR-xxxx` (ultime 4 cifre del MAC).
- **Potenza TX**: bassa di default (`RADIO_Neg4dBm`); in futuro selettore **Basso/Medio/Alto**.
- **Batteria**: CR2032 (~200 mAh reali) → target durata ≥ 6 mesi (stima ~1 anno).

## Chiamate SDK (dal demo ufficiale kkmhogen/KBeaconProDemo_Android)
Scansione:
```java
KBeaconsMgr mgr = KBeaconsMgr.sharedBeaconManager(ctx);
mgr.delegate = this;                      // onBeaconDiscovered(KBeacon[])
mgr.setScanMode(KBeaconsMgr.SCAN_MODE_LOW_LATENCY);
mgr.startScanning();
```
Connessione:
```java
beacon.connect("holyiot8", 20_000, connStateDelegate);  // onConnStateChange(...)
```
Lettura config:
```java
KBCfgCommon c = beacon.getCommonCfg();   // getModel(), getVersion(), nome, batteria
beacon.getSlotCfgList();                 // slot attuali (tipo/adv period/tx)
```
Scrittura config (slot sensore HT):
```java
KBCfgAdvKSensor s = new KBCfgAdvKSensor();
s.setSlotIndex(0);
s.setAdvPeriod(2000f);                    // 2 s
s.setAdvMode(KBAdvMode.Legacy);
s.setTxPower(KBAdvTxPower.RADIO_Neg4dBm);  // bassa
s.setAdvConnectable(true);
s.setAdvTriggerOnly(false);               // sempre in trasmissione
s.setHtSensorInclude(true);               // includi temp/umidita nel broadcast
// + KBCfgSensorHT: intervallo di misura ~2 s (<= periodo adv, cosi ogni pacchetto e fresco)
// + KBCfgCommon: setName("TPR-xxxx")
beacon.modifyConfig(cfgList, callback);
```

## Nota sul formato di advertising
Oggi Tepore legge già il sensore (formato "HolyIoT" 0xffff). Dopo la riconfigurazione via
KBeacon il formato del broadcast **potrebbe cambiare** (KSensor). In Tappa 2 verifico i byte
reali e, se serve, aggiungo il **decoder KSensor** sia all'app (`tepore.html`) sia al firmware
dello schermetto, così la lettura continua a funzionare.

## Piano a tappe
1. **Tappa 1 — connetti + leggi** (plugin Capacitor Android che integra kbeaconlib2):
   scan → connect(`holyiot8`) → mostra modello/firmware/batteria/slot. APK di test → il
   cliente verifica che l'SDK parli col suo sensore.
2. **Tappa 2 — scrivi**: applica la config sopra (HT on, intervalli, TX, nome) + decoder
   del nuovo formato se cambia.
3. **Tappa 3 — iOS** (stesso SDK via pod), rifiniture UI, selettore TX Basso/Medio/Alto.

## Stato
- [x] Protocollo e SDK individuati, API di config estratte dal demo ufficiale.
- [ ] Tappa 1 (connetti + leggi) — in sviluppo.
- [ ] Tappa 2 (scrivi + decoder).
- [ ] Tappa 3 (iOS + TX selezionabile).
