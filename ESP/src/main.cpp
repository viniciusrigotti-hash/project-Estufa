////////////////////////////////////////////////////////////////////////
// bibilotecas e includes
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <TFT_eSPI.h>
#include <DHT.h>
#include "secrets.h"

#define GFXFF 1

////////////////////////////////////////////////////////////////////////
// pinos e sensores
const int PINO_LUZ = 34;
const int PINO_SOLO = 35;
#define PINO_DHT 4

DHT dht(PINO_DHT, DHT11);

// pino do relé e configuração da bomba
const int PINO_RELE = 22;
const bool RELE_ATIVO_EM_LOW = true;   // true se o seu relé liga com LOW

const int SOLO_LIGAR_ABAIXO = 30;                              // % de umidade
const unsigned long TEMPO_REGA = 10000;                         // ms com a bomba ligada
const unsigned long INTERVALO_MINIMO = 30UL * 60UL * 1000UL;   // 30 min entre regas
const int MAX_REGAS_SEGUIDAS = 3;

bool regando = false;
bool jaRegou = false;         // false = ainda não regou desde que ligou: pode regar direto
bool bloqueado = false;       // true depois de MAX_REGAS_SEGUIDAS sem resultado
int regasSeguidas = 0;
unsigned long tInicioRega = 0, tFimRega = 0;

// calibração do sensor de umidade do solo (valores brutos do analogRead)
const int SOLO_SECO = 3500;
const int SOLO_MOLHADO = 1400;

////////////////////////////////////////////////////////////////////////
// tela: cores e layout
TFT_eSPI tft = TFT_eSPI();

constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

const uint16_t COR_FUNDO = rgb(15, 17, 23);
const uint16_t COR_HEADER = rgb(24, 28, 38);
const uint16_t COR_CARD = rgb(30, 34, 45);
const uint16_t COR_BARRA_FUNDO = rgb(55, 60, 75);
const uint16_t COR_TEXTO = rgb(235, 238, 245);
const uint16_t COR_TITULO = rgb(150, 158, 175);
const uint16_t COR_VERDE = rgb(76, 200, 120);
const uint16_t COR_AMARELO = rgb(240, 190, 60);
const uint16_t COR_VERMELHO = rgb(230, 80, 80);
const uint16_t COR_LARANJA = rgb(240, 140, 60);
const uint16_t COR_AZUL = rgb(80, 160, 240);

const int LARGURA = 320;
const int MARGEM = 8;
const int HEADER_H = 28;
const int CARD_W = 148;
const int CARD_H = 94;

const int COL1 = MARGEM;
const int COL2 = MARGEM + CARD_W + MARGEM;
const int LIN1 = HEADER_H + MARGEM;
const int LIN2 = LIN1 + CARD_H + MARGEM;

struct Cartao
{
    const char *titulo;
    const char *unidade;
    int x;
    int y;
    bool semaforo;
    uint16_t corFixa;
};

enum { LUZ, SOLO, TEMPERATURA, UMIDADE_AR };

Cartao cartoes[4] = {
    {"Luz", "%", COL1, LIN1, false, COR_AMARELO},
    {"Solo", "%", COL2, LIN1, true, COR_VERDE},
    {"Temperatura", " C", COL1, LIN2, false, COR_LARANJA},
    {"Umidade ar", "%", COL2, LIN2, false, COR_AZUL},
};

////////////////////////////////////////////////////////////////////////
// estado do programa
float temp = 0, umidAr = 0;
int solo = 0, luz = 0;
bool dhtOk = false, soloOk = false;

int ultimoCodigoFb = 0; // último código HTTP do Firebase (200 = ok)

unsigned long tAnalogico = 0, tDht = 0, tAtual = 0, tHistorico = 0;

////////////////////////////////////////////////////////////////////////
// funções auxiliares
uint16_t corSemaforo(int pct)
{
    if (pct < 30)
        return COR_VERMELHO;
    if (pct < 60)
        return COR_AMARELO;
    return COR_VERDE;
}

int lerAnalogico(int pino)
{
    const int AMOSTRAS = 5;
    long soma = 0;
    for (int i = 0; i < AMOSTRAS; i++)
    {
        soma += analogRead(pino);
        delay(2);
    }
    return soma / AMOSTRAS;
}

////////////////////////////////////////////////////////////////////////
// ligar a bomba
void bomba(bool ligar)
{
    bool nivelAlto = RELE_ATIVO_EM_LOW ? !ligar : ligar;
    digitalWrite(PINO_RELE, nivelAlto ? HIGH : LOW);
}

////////////////////////////////////////////////////////////////////////
// wifi
void conectarWifi()
{
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    WiFi.begin(WIFI_SSID, WIFI_SENHA);

    Serial.print("conectando no wifi");
    unsigned long inicio = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000)
    {
        delay(500);
        Serial.print(".");
    }
    Serial.println();

    if (WiFi.status() == WL_CONNECTED)
    {
        Serial.print("ip: ");
        Serial.println(WiFi.localIP());
    }
    else
    {
        Serial.println("falha ao conectar no wifi.");
    }
}

////////////////////////////////////////////////////////////////////////
// sensores
void lerDht()
{
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    dhtOk = !(isnan(t) || isnan(h));
    if (dhtOk)
    {
        temp = t;
        umidAr = h;
    }
}

void lerAnalogicos()
{
    int soloBruto = lerAnalogico(PINO_SOLO);
    soloOk = (soloBruto >= 100 && soloBruto <= 4000);
    if (soloOk)
    {
        solo = constrain(map(soloBruto, SOLO_SECO, SOLO_MOLHADO, 0, 100), 0, 100);
    }

    int luzBruto = lerAnalogico(PINO_LUZ);
    luz = constrain(map(luzBruto, 0, 4095, 100, 0), 0, 100);

    Serial.printf("T:%.0f U:%.0f Solo:%d (bruto %d) Luz:%d (bruto %d)%s%s%s\n",
                    temp, umidAr, solo, soloBruto, luz, luzBruto,
                    dhtOk ? "" : " [ERRO DHT]",
                    soloOk ? "" : " [ERRO SOLO]",
                    regando ? " [REGANDO]" : "");
}

////////////////////////////////////////////////////////////////////////
// tela
void desenharStatus()
{
    uint16_t cor;
    if (WiFi.status() != WL_CONNECTED)
        cor = COR_VERMELHO;
    else if (ultimoCodigoFb == 200)
        cor = COR_VERDE;
    else
        cor = COR_AMARELO;

    tft.fillCircle(LARGURA - 16, HEADER_H / 2, 5, cor);
}

void desenharLayout()
{
    tft.fillScreen(COR_FUNDO);

    tft.fillRect(0, 0, LARGURA, HEADER_H, COR_HEADER);
    tft.setTextPadding(0);
    tft.setTextDatum(ML_DATUM);
    tft.setTextColor(COR_TEXTO, COR_HEADER);
    tft.setFreeFont(&FreeSansBold12pt7b);
    tft.drawString("Estufa", 10, HEADER_H / 2, GFXFF);

    for (int i = 0; i < 4; i++)
    {
        Cartao &c = cartoes[i];
        tft.fillRoundRect(c.x, c.y, CARD_W, CARD_H, 8, COR_CARD);

        tft.setTextDatum(TL_DATUM);
        tft.setTextColor(COR_TITULO, COR_CARD);
        tft.drawString(c.titulo, c.x + 10, c.y + 8, 2);
    }
}

void atualizarCartao(const Cartao &c, int valor, int pct, bool valido = true)
{
    pct = constrain(pct, 0, 100);
    uint16_t cor = c.semaforo ? corSemaforo(pct) : c.corFixa;
    String texto = valido ? String(valor) + c.unidade : String("--");
    if (!valido)
        pct = 0;

    tft.setFreeFont(&FreeSansBold18pt7b);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(cor, COR_CARD);
    tft.setTextPadding(120);
    tft.drawString(texto, c.x + CARD_W / 2, c.y + 44, GFXFF);

    int bx = c.x + 10;
    int by = c.y + CARD_H - 20;
    int bw = CARD_W - 20;
    int bh = 10;
    int cheio = bw * pct / 100;
    tft.fillRect(bx, by, cheio, bh, cor);
    tft.fillRect(bx + cheio, by, bw - cheio, bh, COR_BARRA_FUNDO);
}

void atualizarTela()
{
    int tempInt = (int)round(temp);

    atualizarCartao(cartoes[LUZ], luz, luz);
    atualizarCartao(cartoes[SOLO], solo, solo, soloOk);
    atualizarCartao(cartoes[TEMPERATURA], tempInt, map(tempInt, 0, 50, 0, 100), dhtOk);
    atualizarCartao(cartoes[UMIDADE_AR], (int)round(umidAr), (int)round(umidAr), dhtOk);
    desenharStatus();
}

////////////////////////////////////////////////////////////////////////
// firebase
// sensor com erro vira "null" no JSON (o firebase não guarda o campo).
String valorJson(bool ok, int valor)
{
    return ok ? String(valor) : String("null");
}

// sobrescrever = true  -> PUT  (troca o valor em /estufa/atual)
// sobrescrever = false -> POST (adiciona um item novo em /estufa/historico)
void enviarFirebase(const char *caminho, bool sobrescrever)
{
    if (WiFi.status() != WL_CONNECTED)
        return;

    String json = "{\"temp\":" + valorJson(dhtOk, (int)round(temp)) +
                  ",\"umid\":" + valorJson(dhtOk, (int)round(umidAr)) +
                  ",\"solo\":" + valorJson(soloOk, solo) +
                  ",\"luz\":" + String(luz) +
                  ",\"ts\":{\".sv\":\"timestamp\"}}";

    WiFiClientSecure client;
    client.setInsecure();
    HTTPClient http;
    http.setTimeout(5000);
    http.begin(client, String(DB_URL) + caminho + ".json");
    http.addHeader("Content-Type", "application/json");

    int codigo = sobrescrever ? http.PUT(json) : http.POST(json);
    http.end();

    ultimoCodigoFb = codigo;
    // 200 = ok | 401 = regras do Firebase | número negativo = sem conexão
    Serial.printf("Firebase %s: %d\n", caminho, codigo);
}

////////////////////////////////////////////////////////////////////////
// dar uma regada
void controlarRega(unsigned long agora)
{
    // 1) regando: espera o tempo acabar
    if (regando)
    {
        if (agora - tInicioRega >= TEMPO_REGA)
        {
            bomba(false);
            regando = false;
            jaRegou = true;
            tFimRega = agora;
        }
        return;
    }

    // 2) solo está bem, zera a contagem de erros
    if (soloOk && solo >= SOLO_LIGAR_ABAIXO)
    {
        regasSeguidas = 0;
        bloqueado = false;
        return;
    }

    // 3) condições pra não regar
    if (!soloOk) return;                                  // sensor sem leitura confiável
    if (bloqueado) return;                                // já regou demais sem resultado
    // a primeira rega depois de ligar não espera intervalo nenhum
    if (jaRegou && agora - tFimRega < INTERVALO_MINIMO) return;

    // 4) solo seco e tudo certo: começa a regar
    if (regasSeguidas >= MAX_REGAS_SEGUIDAS)
    {
        bloqueado = true;
        Serial.println("Rega bloqueada: o solo nao melhorou. Confira agua e sensor.");
        return;
    }

    bomba(true);
    regando = true;
    tInicioRega = agora;
    regasSeguidas++;
    Serial.println("Bomba ligada");
}

////////////////////////////////////////////////////////////////////////
// setup
void setup()
{
    pinMode(PINO_RELE, OUTPUT);  // primeiro vira saída...
    bomba(false);                // ...e já fica no nível "desligado"

    Serial.begin(115200);

    dht.begin();

    tft.init();
    tft.setRotation(1);
    desenharLayout();
    desenharStatus();

    conectarWifi();
    desenharStatus();
}

////////////////////////////////////////////////////////////////////////
// loop
void loop()
{
    unsigned long agora = millis();
    controlarRega(agora);

    // luz, solo e tela: a cada 500 ms
    if (agora - tAnalogico >= 500)
    {
        tAnalogico = agora;
        lerAnalogicos();
        atualizarTela();
    }

    // DHT11: a cada 2 s (é o limite dele)
    if (agora - tDht >= 2000)
    {
        tDht = agora;
        lerDht();
    }

    // firebase: valor atual a cada 5 s (não envia enquanto a bomba está ligada,
    // porque o envio pode travar o loop e atrasar o desligamento)
    if (!regando && agora - tAtual >= 5000)
    {
        tAtual = agora;
        enviarFirebase("/estufa/atual", true);
        desenharStatus();
    }

    // firebase: histórico a cada 60 s
    if (!regando && agora - tHistorico >= 60000)
    {
        tHistorico = agora;
        enviarFirebase("/estufa/historico", false);
        desenharStatus();
    }
}
