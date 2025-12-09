#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

// --- PIN HARDWARE ESP32 ---
// Sostituisci questi pin se hai necessità diverse.
#define LED_PWM_PIN 25      // GPIO 25 per PWM al MOSFET/LED
#define PIR_PIN 26          // GPIO 26 per Input dal PIR

// --- CONFIGURAZIONE PWM LEDC ESP32 ---
const int freq = 5000;        // Frequenza PWM (Hz)
const int ledChannel = 0;     // Canale LEDC 0
const int resolution = 8;     // Risoluzione a 8 bit (0-255)

// --- VARIABILI GLOBALI E STATO ---
int targetBrightness = 128; // Luminosità impostata dallo slider (0-255)
// MODIFICA: Imposta pirEnabled a true di default per l'autonomia
bool pirEnabled = true;     // Stato di abilitazione del PIR (BLE)
bool isLightOn = false;     // Stato attuale della luce (ON/OFF)

// Logica di gestione del tempo PIR
unsigned long lastMotionTime = 0;
const long PIR_OFF_DELAY_MS = 5000; // 5 secondi di ritardo prima dello spegnimento

// --- UUIDs (Mantenuti uguali, usare sempre minuscolo nel HTML) ---
#define SERVICE_UUID "19b10000-e8f2-537e-4f6c-d104768a1214"
#define BRIGHTNESS_CHAR_UUID "19b10001-e8f2-537e-4f6c-d104768a1214"
#define PIR_ENABLE_CHAR_UUID "19b10002-e8f2-537e-4f6c-d104768a1214"
#define LIGHT_STATE_CHAR_UUID "19b10003-e8f2-537e-4f6c-d104768a1214"

// Pointers a oggetti BLE
BLEServer* pServer = NULL;
BLECharacteristic* pBrightnessCharacteristic = NULL;
BLECharacteristic* pPirEnableCharacteristic = NULL;
BLECharacteristic* pLightStateCharacteristic = NULL;
bool deviceConnected = false;
// NUOVA VARIABILE: Flag per il riavvio dell'advertising
bool shouldRestartAdvertising = false; 

// --- FUNZIONI DI UTILITÀ ---

// Funzione per aggiornare lo stato interno della luce e notificare il client
void updateLightState(bool on) {
    if (isLightOn != on) {
        isLightOn = on;
        // Notifica il client se la luce si è accesa/spenta
        if (deviceConnected) {
            uint8_t value = isLightOn ? 1 : 0;
            pLightStateCharacteristic->setValue(&value, 1);
            pLightStateCharacteristic->notify();
        }
    }
}

// Scrive il valore PWM (0-255) al canale LEDC
void setLedBrightness(int brightness) {
    // Il valore va da 0 a 255 per la risoluzione a 8 bit
    ledcWrite(ledChannel, brightness);
    updateLightState(brightness > 0);
}

// --- CALLBACK PER GESTIRE LA CONNESSIONE BLE ---

class MyServerCallbacks: public BLEServerCallbacks {
    void onConnect(BLEServer* pServer) {
        deviceConnected = true;
        Serial.println("Dispositivo BLE Connesso");
    };

    void onDisconnect(BLEServer* pServer) {
        deviceConnected = false;
        Serial.println("Dispositivo BLE Disconnesso");
        // Imposta il flag per riavviare l'advertising in loop()
        shouldRestartAdvertising = true; 
    }
};

// --- CALLBACK PER GESTIRE LE SCRITTURE SULLE CARATTERISTICHE ---

// Gestisce la scrittura della Luminosità (Target PWM)
class BrightnessCallback: public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *pCharacteristic) {
        std::string value = pCharacteristic->getValue();
        if (value.length() > 0) {
            targetBrightness = (uint8_t)value[0];
            Serial.printf("Nuova Luminosità Target: %d\n", targetBrightness);

            // In modalità Manuale, applica immediatamente
            if (!pirEnabled) {
                setLedBrightness(targetBrightness);
            }
        }
    }
};

// Gestisce la scrittura dell'Abilitazione PIR
class PirEnableCallback: public BLECharacteristicCallbacks {
    void onWrite(BLECharacteristic *pCharacteristic) {
        std::string value = pCharacteristic->getValue();
        if (value.length() > 0) {
            bool newPirState = (uint8_t)value[0] == 1;
            
            if (newPirState != pirEnabled) {
                pirEnabled = newPirState;
                Serial.printf("PIR Abilitato: %s\n", pirEnabled ? "SÌ" : "NO");

                if (!pirEnabled) {
                    // Passa a Manuale: applica targetBrightness
                    setLedBrightness(targetBrightness);
                } else {
                    // Passa a PIR: spegni in attesa di movimento
                    // Nota: il tempo di spegnimento è gestito dal timer in handlePirLogic()
                    setLedBrightness(0);
                }
            }
        }
    }
};


// --- LOGICA PIR (Eseguita in loop()) ---

void handlePirLogic() {
    int pirState = digitalRead(PIR_PIN);

    if (pirState == HIGH) {
        // Movimento Rilevato: accendi la luce (al targetBrightness) e resetta il timer
        setLedBrightness(targetBrightness);
        lastMotionTime = millis();
        // Serial.println("Movimento Rilevato");
    } 
    
    // Controlla se è passato il tempo di spegnimento dall'ultima rilevazione
    if (isLightOn && (millis() - lastMotionTime > PIR_OFF_DELAY_MS)) {
        // Tempo scaduto: spegni
        setLedBrightness(0);
        Serial.println("Tempo scaduto, Spegnimento Luce.");
    }
}


// --- SETUP ---

void setup() {
    Serial.begin(115200);
    
    // 1. Configurazione Pin e LEDC (PWM)
    pinMode(PIR_PIN, INPUT); 
    
    // Configura canale LEDC
    ledcSetup(ledChannel, freq, resolution);
    ledcAttachPin(LED_PWM_PIN, ledChannel);
    
    // Imposta lo stato iniziale
    // Se pirEnabled è true (default), spegni in attesa di movimento.
    // Se pirEnabled fosse false, si accenderebbe al targetBrightness.
    setLedBrightness(0);

    // 2. Setup BLE
    BLEDevice::init("LuceNotte_ESP32"); // Nuovo nome per ESP32
    pServer = BLEDevice::createServer();
    pServer->setCallbacks(new MyServerCallbacks());

    // Crea il Servizio
    BLEService *pService = pServer->createService(SERVICE_UUID);

    // 3. Crea le Caratteristiche
    
    // Caratteristica Luminosità (Scrittura e Lettura)
    pBrightnessCharacteristic = pService->createCharacteristic(
                                    BRIGHTNESS_CHAR_UUID,
                                    BLECharacteristic::PROPERTY_READ |
                                    BLECharacteristic::PROPERTY_WRITE 
                                );
    pBrightnessCharacteristic->setCallbacks(new BrightnessCallback());
    uint8_t initialBrightness = targetBrightness;
    pBrightnessCharacteristic->setValue(&initialBrightness, 1);


    // Caratteristica PIR Enable (Scrittura e Lettura)
    pPirEnableCharacteristic = pService->createCharacteristic(
                                PIR_ENABLE_CHAR_UUID,
                                BLECharacteristic::PROPERTY_READ |
                                BLECharacteristic::PROPERTY_WRITE 
                            );
    pPirEnableCharacteristic->setCallbacks(new PirEnableCallback());
    // Inizializza il valore BLE con lo stato di default (true = 1)
    uint8_t initialPir = pirEnabled ? 1 : 0;
    pPirEnableCharacteristic->setValue(&initialPir, 1);


    // Caratteristica Stato Luce (Notifica per Feedback)
    pLightStateCharacteristic = pService->createCharacteristic(
                                LIGHT_STATE_CHAR_UUID,
                                BLECharacteristic::PROPERTY_READ |
                                BLECharacteristic::PROPERTY_NOTIFY 
                            );
    // Aggiunge la descrizione standard per le notifiche
    pLightStateCharacteristic->addDescriptor(new BLE2902());
    uint8_t initialLightState = 0; // Inizia spento
    pLightStateCharacteristic->setValue(&initialLightState, 1);


    // 4. Avvia il Servizio
    pService->start();

    // 5. Avvia l'Advertising
    BLEAdvertising *pAdvertising = BLEDevice::getAdvertising();
    pAdvertising->addServiceUUID(SERVICE_UUID);
    pAdvertising->setScanResponse(true);
    // Aumenta l'intervallo di advertising per una migliore rilevabilità
    pAdvertising->setMinPreferred(0x06);  
    pAdvertising->setMaxPreferred(0x08);
    BLEDevice::startAdvertising();

    Serial.println("ESP32 BLE Advertising avviato (LuceNotte_ESP32)");
}


// --- LOOP ---

void loop() {
    // Gestione Riavvio Advertising dopo disconnessione (soluzione al problema di riconnessione)
    if (shouldRestartAdvertising) {
        delay(500); // Dai il tempo necessario alla pila BLE per pulire la connessione precedente
        pServer->startAdvertising();
        Serial.println("Advertising Riavviato (pronto per nuove connessioni)");
        shouldRestartAdvertising = false;
    }

    // MODIFICA: La logica PIR viene eseguita se il PIR è abilitato, 
    // indipendentemente dallo stato di connessione BLE.
    if (pirEnabled) {
        handlePirLogic();
    }
    
    // In modalità manuale (pirEnabled = false), l'aggiornamento avviene solo onWrite.

    delay(100); // Piccola pausa per risparmiare energia e cicli
}