////////////////////////////////////////////////////////////////////////
// MONITOR E IRRIGAÇÃO DE ESTUFA - VERSÃO PARA ESTUDO (muito comentada)
//
// O que este programa faz, em ordem:
//   1. Deixa a bomba DESLIGADA, liga a tela e desenha a parte fixa do layout.
//   2. Conecta no Wi-Fi.
//   3. O tempo todo: decide se liga ou desliga a bomba de água.
//   4. A cada 0,5 segundo: lê luz e solo e atualiza os números na tela.
//   5. A cada 2 segundos: lê o DHT11 (temperatura e umidade do ar).
//   6. A cada 5 segundos: envia os valores atuais para o Firebase.
//   7. A cada 60 segundos: guarda uma cópia no histórico do Firebase.
//
// A regra da rega, resumida:
//   solo seco (abaixo de 30%) -> liga a bomba por 4 s -> desliga -> espera
//   30 min para a água chegar no sensor -> olha de novo. Se regou 3 vezes
//   seguidas e o solo continua seco, algo está errado (sem água, mangueira
//   solta, sensor fora da terra) e o sistema para de regar sozinho.
//
// Arquivo: src/main.cpp
// Precisa de: include/secrets.h  (Wi-Fi e URL do banco)
////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////
// BIBLIOTECAS
// "#include" copia para o seu programa o código de uma biblioteca.
// <Entre_sinais> = biblioteca instalada; "entre aspas" = arquivo seu.
#include <Arduino.h>          // funções básicas: pinMode, analogRead, millis, delay...
#include <WiFi.h>             // conexão Wi-Fi da ESP32
#include <HTTPClient.h>       // faz requisições HTTP (GET, PUT, POST...)
#include <WiFiClientSecure.h> // conexão segura (HTTPS), que o Firebase exige
#include <TFT_eSPI.h>         // desenha na tela ILI9341
#include <DHT.h>              // lê o sensor DHT11
#include "secrets.h"          // seu arquivo com WIFI_SSID, WIFI_SENHA e DB_URL

// Nome usado pelas funções de fontes grandes da TFT_eSPI (veja drawString abaixo)
#define GFXFF 1

////////////////////////////////////////////////////////////////////////
// PINOS E SENSORES
// "const int" cria um número que nunca muda. Usar nomes em vez de números
// soltos (34, 35...) deixa o código legível e fácil de alterar.
const int PINO_LUZ = 34;  // saída AO do módulo de luz
const int PINO_SOLO = 35; // saída analógica do sensor de solo

// "#define" é parecido com const, mas o compilador troca o nome pelo valor
// antes de compilar. Aqui o pino 4 recebe o fio de dados do DHT11.
#define PINO_DHT 4

// Cria o objeto do sensor. Daqui em diante, "dht" representa o sensor.
// Dois dados: em que pino ele está e qual é o modelo (DHT11).
DHT dht(PINO_DHT, DHT11);

// Calibração do sensor de solo.
// O analogRead devolve de 0 a 4095. Cada sensor devolve valores diferentes,
// então você mede o seu: valor com o sensor no ar (seco) e dentro de um copo
// d'água (molhado), e coloca aqui. O Serial Monitor mostra o valor "bruto".
const int SOLO_SECO = 3500;
const int SOLO_MOLHADO = 1400;

////////////////////////////////////////////////////////////////////////
// BOMBA DE ÁGUA E RELÉ
// A ESP32 não aguenta ligar uma bomba direto no pino: ela manda um sinal
// pequeno para o RELÉ, e o relé (uma chave elétrica) liga a bomba.

const int PINO_RELE = 22; // pino da ESP ligado no IN do módulo de relé

// Muitos módulos de relé funcionam "ao contrário": ligam quando o pino está
// em LOW (nível baixo) e desligam em HIGH. Se o seu for assim, deixe true.
// Se o relé do seu módulo ligar com HIGH, troque para false.
const bool RELE_ATIVO_EM_LOW = true;

// Regras da rega. Mude estes números para ajustar o comportamento.
const int SOLO_LIGAR_ABAIXO = 30; // % de umidade: abaixo disso o solo está seco

// Quanto tempo a bomba fica ligada em cada rega. É um tempo FIXO, e não
// "até o solo ficar úmido", porque o sensor demora para perceber a água
// (ela leva tempo para se espalhar pela terra). Descubra a vazão da sua
// bomba medindo num copo, e ajuste este valor pelo volume de água.
const unsigned long TEMPO_REGA = 4000; // em milissegundos (4 s)

// Tempo mínimo entre o fim de uma rega e o começo da próxima. É esse tempo
// que dá chance da água chegar ao sensor antes de uma nova decisão.
// O "UL" depois do número diz ao compilador que ele é "unsigned long" (um
// número grande). Sem o UL, 30 * 60 * 1000 estoura o limite do int e dá
// um resultado errado. Conta: 30 min x 60 s x 1000 ms.
const unsigned long INTERVALO_MINIMO = 30UL * 60UL * 1000UL;

// Quantas regas seguidas são permitidas sem o solo melhorar. Se passar
// disso, a rega é bloqueada até o solo voltar ao normal.
const int MAX_REGAS_SEGUIDAS = 3;

// Estado da rega. São variáveis globais porque precisam lembrar o que
// aconteceu entre uma volta do loop() e a seguinte.
bool regando = false;  // true enquanto a bomba está ligada
bool jaRegou = false;  // false = ainda não regou desde que a ESP ligou.
                       // Serve para a PRIMEIRA rega não esperar os 30 min.
bool bloqueado = false;// true depois de MAX_REGAS_SEGUIDAS sem resultado
int regasSeguidas = 0; // quantas regas foram feitas sem o solo melhorar

// Marcas de tempo (em ms desde que a ESP ligou):
//   tInicioRega : quando a bomba foi ligada
//   tFimRega    : quando a bomba foi desligada pela última vez
unsigned long tInicioRega = 0, tFimRega = 0;

////////////////////////////////////////////////////////////////////////
// TELA: CORES E LAYOUT

// Cria o objeto da tela. Daqui em diante, "tft" representa a tela.
// Os pinos dela NÃO aparecem aqui: estão no platformio.ini (build_flags).
TFT_eSPI tft = TFT_eSPI();

// Cores no formato RGB565 (16 bits por cor), que é o que a tela entende.
// Esta função converte o jeito normal de escrever cor (vermelho, verde e azul,
// de 0 a 255 cada) para esse formato. "constexpr" = calculada na compilação.
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// Paleta do projeto. Para mudar o visual, mude só estes números.
const uint16_t COR_FUNDO = rgb(15, 17, 23);       // fundo da tela
const uint16_t COR_HEADER = rgb(24, 28, 38);      // faixa de cima
const uint16_t COR_CARD = rgb(30, 34, 45);        // fundo de cada cartão
const uint16_t COR_BARRA_FUNDO = rgb(55, 60, 75); // parte vazia da barra
const uint16_t COR_TEXTO = rgb(235, 238, 245);    // texto principal
const uint16_t COR_TITULO = rgb(150, 158, 175);   // título de cada cartão
const uint16_t COR_VERDE = rgb(76, 200, 120);
const uint16_t COR_AMARELO = rgb(240, 190, 60);
const uint16_t COR_VERMELHO = rgb(230, 80, 80);
const uint16_t COR_LARANJA = rgb(240, 140, 60);
const uint16_t COR_AZUL = rgb(80, 160, 240);

// Medidas do layout. A tela fica deitada (rotação 1): 320 de largura x 240 de altura.
// Tudo é calculado a partir destes números, então mudar um deles reorganiza a tela.
const int LARGURA = 320;
const int MARGEM = 8;    // espaço entre os cartões e as bordas
const int HEADER_H = 28; // altura da faixa de cima
const int CARD_W = 148;  // largura do cartão: (320 - 3 margens de 8) / 2
const int CARD_H = 94;   // altura do cartão: cabem 2 fileiras abaixo da faixa

// Posição (canto superior esquerdo) de cada coluna e de cada linha
const int COL1 = MARGEM;
const int COL2 = MARGEM + CARD_W + MARGEM;
const int LIN1 = HEADER_H + MARGEM;
const int LIN2 = LIN1 + CARD_H + MARGEM;

// Uma "struct" agrupa dados que andam juntos. Cada cartão tem o mesmo
// conjunto de informações, então criamos um molde (Cartao) e usamos 4 vezes.
struct Cartao
{
    const char *titulo;  // texto no topo do cartão
    const char *unidade; // o que aparece depois do número ("%", " C")
    int x;               // posição horizontal
    int y;               // posição vertical
    bool semaforo;       // true: a cor muda conforme o valor
    uint16_t corFixa;    // cor usada quando semaforo = false
};

// Um "enum" dá nomes a números: LUZ = 0, SOLO = 1, TEMPERATURA = 2, UMIDADE_AR = 3.
// Assim escrevemos cartoes[SOLO] em vez de cartoes[1], que é mais claro.
enum { LUZ, SOLO, TEMPERATURA, UMIDADE_AR };

// A lista com os 4 cartões, na mesma ordem do enum acima.
// Cada linha preenche os campos do molde: titulo, unidade, x, y, semaforo, corFixa.
Cartao cartoes[4] = {
    {"Luz", "%", COL1, LIN1, false, COR_AMARELO},
    {"Solo", "%", COL2, LIN1, true, COR_VERDE},
    {"Temperatura", " C", COL1, LIN2, false, COR_LARANJA},
    {"Umidade ar", "%", COL2, LIN2, false, COR_AZUL},
};

////////////////////////////////////////////////////////////////////////
// ESTADO DO PROGRAMA
// Variáveis "globais" (fora de qualquer função) guardam valores que precisam
// continuar existindo entre uma volta do loop() e a próxima.

float temp = 0, umidAr = 0; // última leitura válida do DHT11
int solo = 0, luz = 0;      // valores já convertidos para porcentagem (0 a 100)

// Marcam se a ÚLTIMA leitura deu certo. Se for false, a tela mostra "--".
// O soloOk também é usado pela rega: com o sensor ruim, a bomba nunca liga.
bool dhtOk = false, soloOk = false;

// Último código que o Firebase devolveu. É usado para pintar a bolinha do
// cabeçalho: 200 = deu certo.
int ultimoCodigoFb = 0;

// Guardam "a que horas" cada tarefa rodou pela última vez (em milissegundos
// desde que a ESP ligou). É a base do controle de tempo, explicado no loop().
// Cada tarefa tem o seu relógio porque cada uma roda num ritmo diferente:
//   tAnalogico : luz, solo e tela
//   tDht       : DHT11 (o mais lento)
//   tAtual     : envio dos valores atuais ao Firebase
//   tHistorico : envio do histórico ao Firebase
// (a rega tem os seus próprios relógios, tInicioRega e tFimRega, lá em cima)
unsigned long tAnalogico = 0, tDht = 0, tAtual = 0, tHistorico = 0;

////////////////////////////////////////////////////////////////////////
// FUNÇÕES AUXILIARES

// Escolhe a cor conforme a porcentagem: pouco = vermelho, médio = amarelo,
// bastante = verde. Só é usada nos cartões com semaforo = true (o do solo).
uint16_t corSemaforo(int pct)
{
    if (pct < 30)
        return COR_VERMELHO;
    if (pct < 60)
        return COR_AMARELO;
    return COR_VERDE;
}

// Lê um pino analógico várias vezes e devolve a média.
// O conversor analógico da ESP32 oscila bastante; a média suaviza o número.
int lerAnalogico(int pino)
{
    // Quantas leituras entram na média. Com 5, cada pino gasta cerca de 10 ms
    // (5 x delay de 2 ms). Mais amostras = número mais estável, porém mais lento.
    // Ter o número em UMA constante evita esquecer de trocá-lo em dois lugares.
    const int AMOSTRAS = 5;

    long soma = 0; // "long" porque a soma de várias leituras de até 4095 pode passar do limite de alguns int
    for (int i = 0; i < AMOSTRAS; i++)
    {
        soma += analogRead(pino); // devolve de 0 a 4095
        delay(2);                 // pausa curta entre as leituras
    }
    return soma / AMOSTRAS;
}

////////////////////////////////////////////////////////////////////////
// BOMBA
// Liga ou desliga a bomba. O resto do programa só diz bomba(true) ou
// bomba(false) e não precisa saber se o relé é ativo em LOW ou em HIGH:
// essa "tradução" fica toda aqui dentro, num lugar só.
void bomba(bool ligar)
{
    // Tabela da tradução:
    //   relé ativo em LOW : ligar -> pino LOW  | desligar -> pino HIGH
    //   relé ativo em HIGH: ligar -> pino HIGH | desligar -> pino LOW
    // Em LOW o nível é o contrário do pedido (por isso o "!"), em HIGH é igual.
    bool nivelAlto = RELE_ATIVO_EM_LOW ? !ligar : ligar;

    // digitalWrite coloca o pino em HIGH (3,3 V) ou LOW (0 V)
    digitalWrite(PINO_RELE, nivelAlto ? HIGH : LOW);
}

////////////////////////////////////////////////////////////////////////
// WI-FI
void conectarWifi()
{
    WiFi.mode(WIFI_STA);          // modo "estação": a ESP é cliente de um roteador
    WiFi.setAutoReconnect(true);  // se a conexão cair, ela tenta voltar sozinha
    WiFi.begin(WIFI_SSID, WIFI_SENHA); // começa a conectar (não espera terminar)

    Serial.print("Conectando no Wi-Fi");

    // Espera até conectar OU até passarem 20 segundos, o que vier primeiro.
    // Sem o limite de tempo, uma senha errada travaria o programa para sempre.
    unsigned long inicio = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - inicio < 20000)
    {
        delay(500);
        Serial.print(".");
    }
    Serial.println();

    if (WiFi.status() == WL_CONNECTED)
    {
        Serial.print("IP: ");
        Serial.println(WiFi.localIP()); // endereço da ESP na sua rede
    }
    else
    {
        Serial.println("Falha no Wi-Fi. Confira nome, senha e se a rede e 2,4 GHz.");
    }
}

////////////////////////////////////////////////////////////////////////
// SENSORES
// As duas funções abaixo só LÊEM e guardam nas variáveis globais. Não desenham nada.
// Separar "ler" de "desenhar" deixa cada função com uma única tarefa.
//
// Também separamos o DHT11 dos sensores analógicos porque eles têm ritmos
// diferentes: o DHT11 só entrega uma leitura nova a cada 2 segundos, e luz e
// solo podem ser lidos várias vezes por segundo. Cada um é chamado no seu
// próprio intervalo, lá no loop().

// --- DHT11 (temperatura e umidade do ar) ---
void lerDht()
{
    float t = dht.readTemperature(); // em graus Celsius
    float h = dht.readHumidity();    // em porcentagem

    // Se a leitura falhar, o DHT devolve NaN ("not a number").
    // isnan() detecta isso. Nunca use um NaN como se fosse um valor real.
    dhtOk = !(isnan(t) || isnan(h));
    if (dhtOk)
    {
        temp = t;
        umidAr = h;
    }
}

// --- Solo e luz (sensores analógicos) ---
void lerAnalogicos()
{
    // Solo
    int soloBruto = lerAnalogico(PINO_SOLO);

    // Valores muito baixos ou muito altos indicam sensor desconectado ou com
    // defeito (um sensor funcionando fica entre esses limites).
    soloOk = (soloBruto >= 100 && soloBruto <= 4000);
    if (soloOk)
    {
        // map() converte de uma faixa para outra: SOLO_SECO vira 0 e
        // SOLO_MOLHADO vira 100. Os números "invertidos" (3500 -> 1400) são
        // normais aqui porque o sensor dá valor ALTO quando está seco.
        // constrain() garante que o resultado fique entre 0 e 100.
        solo = constrain(map(soloBruto, SOLO_SECO, SOLO_MOLHADO, 0, 100), 0, 100);
    }

    // Luz
    int luzBruto = lerAnalogico(PINO_LUZ);
    // Neste módulo o valor CAI quando tem mais luz, então invertemos a escala:
    // 0 (bruto) vira 100% de luz e 4095 (bruto) vira 0%.
    luz = constrain(map(luzBruto, 0, 4095, 100, 0), 0, 100);

    // Imprime tudo no Serial Monitor. Serve para conferir e para calibrar.
    // Como esta função roda a cada 0,5 s, a linha aparece 2 vezes por segundo.
    // Temperatura e umidade são a última leitura válida do DHT11 (que só muda
    // a cada 2 s).
    // printf funciona assim: %.0f = número decimal sem casas, %d = inteiro,
    // %s = texto. Cada um é trocado, na ordem, pelos valores depois da vírgula.
    Serial.printf("T:%.0f U:%.0f Solo:%d (bruto %d) Luz:%d (bruto %d)%s%s%s\n",
                  temp, umidAr, solo, soloBruto, luz, luzBruto,
                  dhtOk ? "" : " [ERRO DHT]",   // "condição ? se_verdade : se_falso"
                  soloOk ? "" : " [ERRO SOLO]",
                  regando ? " [REGANDO]" : "");
}

////////////////////////////////////////////////////////////////////////
// TELA

// Bolinha no canto do cabeçalho que mostra o estado da conexão:
//   vermelha = sem Wi-Fi | amarela = Wi-Fi ok, Firebase ainda não confirmou
//   verde = último envio ao Firebase deu certo (código 200)
void desenharStatus()
{
    uint16_t cor;
    if (WiFi.status() != WL_CONNECTED)
        cor = COR_VERMELHO;
    else if (ultimoCodigoFb == 200)
        cor = COR_VERDE;
    else
        cor = COR_AMARELO;

    // fillCircle(x do centro, y do centro, raio, cor)
    tft.fillCircle(LARGURA - 16, HEADER_H / 2, 5, cor);
}

// Desenha a parte FIXA da tela: fundo, cabeçalho e os cartões vazios.
// É chamada uma vez só, no setup(). Nunca é redesenhada, e por isso a tela
// não pisca: depois só os números e as barras mudam.
void desenharLayout()
{
    tft.fillScreen(COR_FUNDO); // pinta a tela inteira

    // Faixa do cabeçalho: fillRect(x, y, largura, altura, cor)
    tft.fillRect(0, 0, LARGURA, HEADER_H, COR_HEADER);

    // Configurações de texto. Elas "ficam valendo" para os próximos
    // drawString até você mudar de novo:
    tft.setTextPadding(0);      // sem área extra apagada em volta do texto
    tft.setTextDatum(ML_DATUM); // ponto de referência do texto: meio da esquerda
    tft.setTextColor(COR_TEXTO, COR_HEADER); // cor do texto, cor do fundo do texto
    tft.setFreeFont(&FreeSansBold12pt7b);    // fonte (vem com a biblioteca)

    // drawString(texto, x, y, fonte). O último parâmetro (GFXFF) avisa que
    // estamos usando uma fonte "free font", escolhida na linha de cima.
    tft.drawString("Estufa", 10, HEADER_H / 2, GFXFF);

    // Desenha os 4 cartões percorrendo a lista
    for (int i = 0; i < 4; i++)
    {
        Cartao &c = cartoes[i]; // "&" = usa o próprio cartão, sem copiar

        // fillRoundRect(x, y, largura, altura, raio_da_curva, cor)
        tft.fillRoundRect(c.x, c.y, CARD_W, CARD_H, 8, COR_CARD);

        tft.setTextDatum(TL_DATUM); // referência: canto de cima, à esquerda
        tft.setTextColor(COR_TITULO, COR_CARD);
        tft.drawString(c.titulo, c.x + 10, c.y + 8, 2); // fonte número 2 (simples)
    }
}

// Atualiza SÓ o número e a barra de um cartão.
//   c      : qual cartão
//   valor  : número a mostrar
//   pct    : de 0 a 100, define o tamanho da barra
//   valido : false mostra "--" (leitura com erro). O "= true" é o valor padrão:
//            se você não passar este parâmetro, ele vale true.
void atualizarCartao(const Cartao &c, int valor, int pct, bool valido = true)
{
    pct = constrain(pct, 0, 100);

    // Se o cartão for do tipo semáforo, a cor vem do valor; senão, é a fixa.
    uint16_t cor = c.semaforo ? corSemaforo(pct) : c.corFixa;

    // "String" é o tipo de texto do Arduino. Junta o número com a unidade: "24 C"
    String texto = valido ? String(valor) + c.unidade : String("--");
    if (!valido)
        pct = 0; // barra vazia quando há erro

    // Número grande no meio do cartão
    tft.setFreeFont(&FreeSansBold18pt7b);
    tft.setTextDatum(MC_DATUM);      // referência: centro do texto
    tft.setTextColor(cor, COR_CARD); // com a cor de fundo informada, o texto
                                     // novo apaga o antigo ao ser desenhado
    tft.setTextPadding(120);         // apaga 120 px de largura em volta antes de
                                     // escrever (sobras de "100%" para "9%", por exemplo)
    tft.drawString(texto, c.x + CARD_W / 2, c.y + 44, GFXFF);

    // Barra de progresso
    int bx = c.x + 10;           // início da barra
    int by = c.y + CARD_H - 20;  // altura da barra dentro do cartão
    int bw = CARD_W - 20;        // largura total da barra
    int bh = 10;                 // espessura
    int cheio = bw * pct / 100;  // quantos pixels ficam preenchidos

    tft.fillRect(bx, by, cheio, bh, cor);                          // parte cheia
    tft.fillRect(bx + cheio, by, bw - cheio, bh, COR_BARRA_FUNDO); // parte vazia
}

// Junta tudo: manda cada valor para o seu cartão
void atualizarTela()
{
    int tempInt = (int)round(temp); // arredonda e converte para inteiro

    atualizarCartao(cartoes[LUZ], luz, luz);
    atualizarCartao(cartoes[SOLO], solo, solo, soloOk);
    // A barra da temperatura vai de 0 a 50 graus (map converte para 0-100%)
    atualizarCartao(cartoes[TEMPERATURA], tempInt, map(tempInt, 0, 50, 0, 100), dhtOk);
    atualizarCartao(cartoes[UMIDADE_AR], (int)round(umidAr), (int)round(umidAr), dhtOk);
    desenharStatus();
}

////////////////////////////////////////////////////////////////////////
// FIREBASE
// Não usamos biblioteca do Firebase: o Realtime Database aceita requisições
// HTTP normais. Escrever é só enviar um JSON para uma URL que termina em .json
//   PUT  -> grava no caminho, trocando o que já existe
//   POST -> cria um item novo dentro do caminho, com um identificador único

// Transforma um valor em texto para colocar no JSON. Se o sensor deu erro,
// devolve "null", que no Firebase significa "sem valor" (o campo não é gravado).
String valorJson(bool ok, int valor)
{
    return ok ? String(valor) : String("null");
}

//   caminho      : onde gravar, por exemplo "/estufa/atual"
//   sobrescrever : true = PUT (troca) | false = POST (adiciona um item novo)
void enviarFirebase(const char *caminho, bool sobrescrever)
{
    // Sem Wi-Fi não adianta tentar
    if (WiFi.status() != WL_CONNECTED)
        return;

    // Monta o JSON na mão, juntando pedaços de texto. O resultado fica assim:
    // {"temp":24,"umid":60,"solo":45,"luz":80,"ts":{".sv":"timestamp"}}
    // O \" é como se escreve uma aspa dentro de um texto.
    // O campo "ts" é especial: o próprio Firebase troca pela hora do servidor.
    String json = "{\"temp\":" + valorJson(dhtOk, (int)round(temp)) +
                  ",\"umid\":" + valorJson(dhtOk, (int)round(umidAr)) +
                  ",\"solo\":" + valorJson(soloOk, solo) +
                  ",\"luz\":" + String(luz) +
                  ",\"ts\":{\".sv\":\"timestamp\"}}";

    WiFiClientSecure client;
    client.setInsecure(); // não confere o certificado do servidor. É simples e
                          // funciona, mas não protege contra um servidor falso.
    HTTPClient http;
    http.setTimeout(5000); // desiste se o servidor não responder em 5 segundos

    // Endereço completo, por exemplo:
    // https://seu-projeto-default-rtdb.firebaseio.com/estufa/atual.json
    http.begin(client, String(DB_URL) + caminho + ".json");
    http.addHeader("Content-Type", "application/json"); // avisa que o corpo é JSON

    // Envia. O resultado é o código da resposta HTTP.
    int codigo = sobrescrever ? http.PUT(json) : http.POST(json);
    http.end(); // fecha a conexão

    ultimoCodigoFb = codigo; // guarda para pintar a bolinha de status

    // 200 = ok | 401 ou 403 = as regras do Firebase bloquearam | número
    // negativo = não conseguiu nem se comunicar (Wi-Fi ou internet)
    Serial.printf("Firebase %s: %d\n", caminho, codigo);
}

////////////////////////////////////////////////////////////////////////
// REGA
// O cérebro da irrigação. É chamada a CADA volta do loop() e decide, só
// olhando o estado atual, o que fazer. Ela nunca usa delay(): se usasse,
// o programa inteiro travaria durante a rega (tela parada, sem Firebase).
//
// Em vez disso, a função funciona como uma "máquina de dois estados":
//   regando     -> só espera o tempo da rega acabar e desliga a bomba
//   NÃO regando -> avalia se deve começar uma rega nova
//
//   agora : o valor de millis() desta volta do loop
void controlarRega(unsigned long agora)
{
    // 1) ESTADO "REGANDO": só espera o tempo acabar.
    if (regando)
    {
        // "agora - tInicioRega" = há quanto tempo a bomba está ligada
        if (agora - tInicioRega >= TEMPO_REGA)
        {
            bomba(false);       // desliga a bomba
            regando = false;
            jaRegou = true;     // a partir daqui vale o intervalo mínimo
            tFimRega = agora;   // anota quando terminou (o intervalo conta daqui)
        }
        return; // enquanto rega, não decide mais nada
    }

    // 2) SOLO ESTÁ BOM: zera a contagem de falhas e a trava.
    // Se o solo chegou em 30% ou mais, a rega funcionou, então começamos
    // do zero. (O "soloOk" evita confiar numa leitura de sensor com defeito.)
    if (soloOk && solo >= SOLO_LIGAR_ABAIXO)
    {
        regasSeguidas = 0;
        bloqueado = false;
        return;
    }

    // 3) CONDIÇÕES EM QUE NÃO SE DEVE REGAR. Cada "return" cancela a rega.
    if (!soloOk)
        return; // sensor sem leitura confiável: não regar às cegas
    if (bloqueado)
        return; // já regou demais sem resultado: espera você olhar o sistema

    // Ainda está dentro do intervalo mínimo desde a última rega? Então espera.
    // O "jaRegou &&" faz a regra valer só depois da primeira rega: assim, logo
    // que a ESP liga, se o solo estiver seco ela já pode regar.
    if (jaRegou && agora - tFimRega < INTERVALO_MINIMO)
        return;

    // 4) SOLO SECO E TUDO CERTO. Antes de regar, confere o limite de regas.
    // Se já regou MAX_REGAS_SEGUIDAS vezes e o solo continua seco, algo está
    // errado (reservatório vazio, mangueira solta, sensor fora da terra).
    // Sem esta trava, um defeito viraria alagamento.
    if (regasSeguidas >= MAX_REGAS_SEGUIDAS)
    {
        bloqueado = true;
        Serial.println("Rega bloqueada: o solo nao melhorou. Confira agua e sensor.");
        return;
    }

    // Tudo certo: liga a bomba e anota o começo.
    bomba(true);
    regando = true;
    tInicioRega = agora;
    regasSeguidas++; // conta mais uma rega seguida
    Serial.println("Bomba ligada");
}

////////////////////////////////////////////////////////////////////////
// SETUP
// Roda UMA vez, quando a ESP liga ou reinicia.
void setup()
{
    // A bomba é a primeira coisa: o pino vira saída e já fica no nível
    // "desligado", para a bomba não disparar por engano na partida.
    pinMode(PINO_RELE, OUTPUT);
    bomba(false);

    Serial.begin(115200); // inicia o Serial Monitor (mesma velocidade do platformio.ini)

    dht.begin(); // inicia o sensor DHT11

    tft.init();          // inicia a tela
    tft.setRotation(1);  // 1 = deitada (paisagem). Teste 0 a 3 se ficar torta
    desenharLayout();    // desenha a parte fixa
    desenharStatus();    // bolinha vermelha enquanto não há Wi-Fi

    conectarWifi();      // pode levar alguns segundos
    desenharStatus();    // atualiza a bolinha depois de tentar conectar
}

////////////////////////////////////////////////////////////////////////
// LOOP
// Roda sem parar, depois do setup().
//
// Controle de tempo com millis():
// millis() devolve quantos milissegundos se passaram desde que a ESP ligou.
// Em vez de usar delay() (que trava tudo), cada tarefa guarda "quando rodei
// pela última vez" e só roda de novo se já passou o tempo que ela precisa.
// Assim várias tarefas, cada uma no seu ritmo, convivem no mesmo loop.
void loop()
{
    unsigned long agora = millis();

    // Tarefa 0: a rega. Fica FORA de qualquer timer de propósito: precisa
    // rodar a cada volta para desligar a bomba na hora certa. Se ela esperasse
    // um timer de 500 ms, a bomba poderia passar do tempo.
    controlarRega(agora);

    // Tarefa 1: luz, solo e tela, a cada 0,5 segundo (500 ms).
    // Os sensores analógicos não têm limite prático de velocidade; o que
    // limita aqui é só o tempo que a leitura e o desenho levam.
    if (agora - tAnalogico >= 500)
    {
        tAnalogico = agora;
        lerAnalogicos();
        atualizarTela();
    }

    // Tarefa 2: DHT11, a cada 2 segundos (2000 ms).
    // Esse é o limite do sensor: pedir mais rápido não o danifica, mas ele
    // devolveria a leitura antiga ou um erro. Entre uma leitura e outra, a
    // tela continua mostrando o último valor válido.
    if (agora - tDht >= 2000)
    {
        tDht = agora;
        lerDht();
    }

    // Tarefa 3: envia os valores atuais ao Firebase, a cada 5 segundos.
    // O "!regando" impede o envio enquanto a bomba está ligada: o envio pode
    // travar o loop por alguns segundos e a bomba passaria do tempo.
    // (Se o envio é pulado, o relógio tAtual não anda, e ele roda logo que a
    // rega termina.)
    if (!regando && agora - tAtual >= 5000)
    {
        tAtual = agora;
        enviarFirebase("/estufa/atual", true); // PUT: substitui o valor anterior
        desenharStatus();                      // atualiza a bolinha com o resultado
    }

    // Tarefa 4: guarda no histórico, a cada 60 segundos (também só sem rega)
    if (!regando && agora - tHistorico >= 60000)
    {
        tHistorico = agora;
        enviarFirebase("/estufa/historico", false); // POST: adiciona um item novo
        desenharStatus();
    }

    // Observação: enviar ao Firebase leva de 0,5 a 2 segundos por causa da
    // conexão segura, e durante esse tempo a tela não atualiza. Isso é normal.
}
