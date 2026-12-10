/*
  Sistema inteligente de gestión de residuos — SIMULACIÓN (avance)
  Programación II · UNT · ESP32 en Wokwi

  En la simulación:
   - Botón amarillo "Metal"  = sensor inductivo (detecta metal)
   - Botón verde "Objeto"    = sensor IR del embudo (hay un residuo)
   - Perilla                 = sensor de lluvia (humedad, 0–100 %)
   - Ultrasónico             = presencia de la persona
   - Balanza (HX711)         = peso
   - Motor paso a paso       = base giratoria con 3 recipientes
*/

#include <ESP32Servo.h>
#include <LiquidCrystal_I2C.h>
#include <HX711.h>

// ---------- Pines ----------
const int PIN_TRIG     = 23;
const int PIN_ECHO     = 32;
const int PIN_TAPA     = 33;
const int PIN_FLAP     = 25;
const int PIN_STEP     = 26;
const int PIN_DIR      = 27;
const int PIN_METAL    = 18;
const int PIN_OBJETO   = 19;
const int PIN_HUMEDAD  = 34;
const int PIN_BUZZER   = 4;
const int PIN_HX_DT    = 16;
const int PIN_HX_SCK   = 17;

// ---------- Ajustes ----------
const int   DISTANCIA_MAX_CM   = 40;    // la persona debe estar a 40 cm o menos
const long  TIEMPO_PRESENCIA   = 1500;  // ... durante 1,5 s
const long  TIEMPO_ESPERA_OBJ  = 8000;  // si no echa nada en 8 s, se cierra
const int   UMBRAL_HUMEDAD     = 20;    // más de 20 % = húmedo
const float PESO_MINIMO_G      = 5;     // menos de 5 g no se registra
const float CAPACIDAD_G        = 1500;  // peso máximo por recipiente
const int   PASOS_POR_VUELTA   = 200;   // motor de Wokwi (el 28BYJ-48 real tiene 2048)

// ---------- Objetos ----------
Servo tapa, flap;
LiquidCrystal_I2C lcd(0x27, 20, 4);
HX711 balanza;

// ---------- Estados ----------
enum Estado { REPOSO, PRESENCIA, ABIERTA, CLASIFICANDO, DEPOSITANDO, REGISTRANDO, CERRANDO };
Estado estado = REPOSO;
unsigned long t0 = 0;

// Tipos de residuo: 0 = metal, 1 = húmedo, 2 = seco
const char* NOMBRE_TIPO[3] = { "METAL", "HUMEDO", "SECO" };
int   tipoActual = 0;
float pesoAcumulado[3] = { 0, 0, 0 };
bool  alertaEnviada[3] = { false, false, false };
float pesoAntes = 0;

// ================= Funciones de sensores =================
long distanciaCm() {
  digitalWrite(PIN_TRIG, LOW);  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH); delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long duracion = pulseIn(PIN_ECHO, HIGH, 30000);
  if (duracion == 0) return 999;          // no detectó nada
  return duracion / 58;
}

bool hayObjeto()  { return digitalRead(PIN_OBJETO) == LOW; }  // botón presionado
bool esMetal()    { return digitalRead(PIN_METAL)  == LOW; }

int humedadPct() {
  long suma = 0;
  for (int i = 0; i < 3; i++) { suma += analogRead(PIN_HUMEDAD); delay(20); }
  return (suma / 3) * 100 / 4095;
}

float leerPeso() { return balanza.get_units(5); }

// ================= Actuadores =================
void girarPasos(int pasos) {
  digitalWrite(PIN_DIR, pasos >= 0 ? HIGH : LOW);
  for (int i = 0; i < abs(pasos); i++) {
    digitalWrite(PIN_STEP, HIGH); delayMicroseconds(1500);
    digitalWrite(PIN_STEP, LOW);  delayMicroseconds(1500);
  }
}

// Cada recipiente está a 120°: metal 0°, húmedo 120°, seco 240°
int pasosHasta(int tipo) { return tipo * PASOS_POR_VUELTA / 3; }

void pitido(int veces) {
  for (int i = 0; i < veces; i++) {
    tone(PIN_BUZZER, 1000, 150); delay(250);
  }
}

void mostrar(const char* l1, const char* l2 = "", const char* l3 = "", const char* l4 = "") {
  lcd.clear();
  lcd.setCursor(0, 0); lcd.print(l1);
  lcd.setCursor(0, 1); lcd.print(l2);
  lcd.setCursor(0, 2); lcd.print(l3);
  lcd.setCursor(0, 3); lcd.print(l4);
}

void pantallaReposo() {
  char linea[21];
  float total = pesoAcumulado[0] + pesoAcumulado[1] + pesoAcumulado[2];
  snprintf(linea, sizeof(linea), "Reciclado: %.0f g", total);
  mostrar("CONTENEDOR UNT", linea, "", "Acercate a reciclar");
}

// ================= Programa principal =================
void setup() {
  Serial.begin(115200);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_METAL, INPUT_PULLUP);
  pinMode(PIN_OBJETO, INPUT_PULLUP);
  pinMode(PIN_STEP, OUTPUT);
  pinMode(PIN_DIR, OUTPUT);

  tapa.setPeriodHertz(50); tapa.attach(PIN_TAPA, 500, 2400);
  flap.setPeriodHertz(50); flap.attach(PIN_FLAP, 500, 2400);
  tapa.write(0); flap.write(0);              // todo cerrado

  lcd.init(); lcd.backlight();

  balanza.begin(PIN_HX_DT, PIN_HX_SCK);
  balanza.set_scale(420.0983);               // calibración de la celda de 5 kg en Wokwi
  balanza.tare();
  pesoAntes = leerPeso();

  pantallaReposo();
  Serial.println("Sistema listo");
}

void loop() {
  switch (estado) {

    case REPOSO:
      if (distanciaCm() <= DISTANCIA_MAX_CM) {
        t0 = millis();
        estado = PRESENCIA;
        Serial.println("-> PRESENCIA");
      }
      break;

    case PRESENCIA:
      if (distanciaCm() > DISTANCIA_MAX_CM) {          // se fue: solo pasaba
        estado = REPOSO;
        Serial.println("-> REPOSO (solo pasaba)");
      } else if (millis() - t0 >= TIEMPO_PRESENCIA) {  // se quedó 1,5 s
        tapa.write(90);
        mostrar("Tapa abierta", "", "Echa tu residuo");
        t0 = millis();
        estado = ABIERTA;
        Serial.println("-> ABIERTA");
      }
      break;

    case ABIERTA:
      if (hayObjeto()) {
        tapa.write(0);
        estado = CLASIFICANDO;
        Serial.println("-> CLASIFICANDO");
      } else if (millis() - t0 >= TIEMPO_ESPERA_OBJ) {
        estado = CERRANDO;
      }
      break;

    case CLASIFICANDO: {
      mostrar("Clasificando...");
      int h = humedadPct();
      if (esMetal())                 tipoActual = 0;
      else if (h > UMBRAL_HUMEDAD)   tipoActual = 1;
      else                           tipoActual = 2;
      Serial.printf("Humedad: %d %%  ->  tipo: %s\n", h, NOMBRE_TIPO[tipoActual]);
      estado = DEPOSITANDO;
      break;
    }

    case DEPOSITANDO: {
      mostrar("Detectado:", NOMBRE_TIPO[tipoActual], "", "Depositando...");
      int pasos = pasosHasta(tipoActual);
      girarPasos(pasos);           // gira la base al recipiente
      flap.write(90); delay(1500); // suelta el residuo
      flap.write(0);  delay(1000);
      girarPasos(-pasos);          // vuelve a la posición inicial
      estado = REGISTRANDO;
      break;
    }

    case REGISTRANDO: {
      float pesoDespues = leerPeso();
      float gramos = pesoDespues - pesoAntes;
      pesoAntes = pesoDespues;

      if (gramos > PESO_MINIMO_G) {
        pesoAcumulado[tipoActual] += gramos;
        char l2[21], l3[21];
        snprintf(l2, sizeof(l2), "%s  %.0f g", NOMBRE_TIPO[tipoActual], gramos);
        snprintf(l3, sizeof(l3), "Total: %.0f g", pesoAcumulado[tipoActual]);
        mostrar("Gracias por reciclar", l2, l3);
        pitido(1);
        // Aquí, en el sistema final, se envía el evento a la base de datos
        Serial.printf("EVENTO: tipo=%s peso=%.1f g acumulado=%.1f g\n",
                      NOMBRE_TIPO[tipoActual], gramos, pesoAcumulado[tipoActual]);
      } else {
        mostrar("No se detecto peso", "", "No se registra");
        Serial.println("Sin peso: no se registra");
      }
      delay(2500);

      // Alerta de recipiente lleno (una sola vez)
      if (pesoAcumulado[tipoActual] >= CAPACIDAD_G && !alertaEnviada[tipoActual]) {
        alertaEnviada[tipoActual] = true;
        mostrar("!! ALERTA !!", NOMBRE_TIPO[tipoActual], "Recipiente LLENO");
        pitido(3);
        Serial.printf("ALERTA: recipiente %s lleno\n", NOMBRE_TIPO[tipoActual]);
        delay(2500);
      }
      pantallaReposo();
      estado = REPOSO;
      break;
    }

    case CERRANDO:
      if (!hayObjeto()) {          // boca libre: se puede cerrar
        tapa.write(0);
        Serial.println("Nadie echo nada: se cierra sin registrar");
        pantallaReposo();
        estado = REPOSO;
      }
      break;
  }
  delay(100);
}