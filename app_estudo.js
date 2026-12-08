////////////////////////////////////////////////////////////////////////
// SITE DA ESTUFA - VERSÃO PARA ESTUDO (muito comentada)
//
// O que este arquivo faz:
//   1. Conecta no Firebase e escuta os dados que a ESP32 envia.
//   2. Mostra cada valor num cartão (número, barra, desenho e estado).
//   3. Mostra uma tabela com as últimas 10 leituras.
//   4. Mostra se a ESP32 está online ou offline.
//
// Para usar, renomeie este arquivo para app.js (é o nome que o
// index.html procura).
////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////
// IMPORTAÇÕES
// "import { a, b } from 'endereço'" traz funções prontas de outro arquivo.
// Aqui vêm do Firebase, direto da internet. Isso só funciona porque o
// index.html carrega este arquivo com type="module".
import { initializeApp } from "https://www.gstatic.com/firebasejs/10.12.2/firebase-app.js";
import {
  getDatabase, // conecta no Realtime Database
  ref,         // aponta para um caminho do banco, ex.: ref(db, "estufa/atual")
  onValue,     // "avise-me toda vez que esse caminho mudar"
  query,       // monta uma consulta (ex.: só as últimas N entradas)
  limitToLast  // limita a consulta aos últimos N itens
} from "https://www.gstatic.com/firebasejs/10.12.2/firebase-database.js";

////////////////////////////////////////////////////////////////////////
// CONFIGURAÇÃO DO FIREBASE
// Estes dados identificam o seu projeto. Em sites, essa configuração é
// pública por natureza: quem protege os dados são as REGRAS do banco.
const firebaseConfig = {
  apiKey: "AIzaSyAUKXBwWRhgZOwI3NTibBzHh3duuDRNSyE",
  authDomain: "projeto-sensor---dados.firebaseapp.com",
  databaseURL: "https://projeto-sensor---dados-default-rtdb.firebaseio.com",
  projectId: "projeto-sensor---dados",
  storageBucket: "projeto-sensor---dados.firebasestorage.app",
  messagingSenderId: "643631878953",
  appId: "1:643631878953:web:caf54bceadd37a4c021d38",
  measurementId: "G-CDWQ6E8R22"
};

// initializeApp liga o seu projeto; getDatabase pega o banco dele.
// "db" é o que passamos para ref() sempre que formos ler algo.
const db = getDatabase(initializeApp(firebaseConfig));

////////////////////////////////////////////////////////////////////////
// ATALHOS
// "const" cria uma variável que não pode ser reatribuída. "let" cria uma que
// pode (aparece mais abaixo, em ultimoTs).
//
// "id => ..." é uma ARROW FUNCTION: um jeito curto de escrever uma função.
// Equivale a: function (id) { return document.getElementById(id); }
// Assim, $("temp") busca na página o elemento com id="temp".
const $ = id => document.getElementById(id);

// Prende um número entre 0 e 1: se for menor que 0 vira 0, se for maior que 1
// vira 1. Math.min escolhe o menor dos dois e Math.max o maior.
const entre01 = n => Math.max(0, Math.min(1, n));

////////////////////////////////////////////////////////////////////////
// CONFIGURAÇÃO DOS CARTÕES
// Um OBJETO agrupa dados com nomes: { chave: valor, ... }.
// Cada sensor (temp, umid, solo, luz) tem:
//   min e max : a escala da barra (0 a 50 °C, 0 a 100 %)
//   faixa     : [mínimo ideal, máximo ideal], onde fica a zona colorida
//   un        : unidade mostrada depois do número
//   baixo/alto: texto mostrado quando o valor fica abaixo/acima da faixa
//
// Dica: os nomes das chaves (temp, umid, solo, luz) são os MESMOS que a ESP32
// grava no Firebase e que aparecem nos ids do HTML. É isso que permite um
// único loop (for...in) cuidar dos quatro cartões.
const cfg = {
  temp: { min: 0, max: 50, faixa: [20, 30], un: "°C", baixo: "Frio", alto: "Quente" },
  umid: { min: 0, max: 100, faixa: [50, 80], un: "%", baixo: "Baixa", alto: "Alta" },
  solo: { min: 0, max: 100, faixa: [30, 70], un: "%", baixo: "Seco", alto: "Encharcado" },
  luz: { min: 0, max: 100, faixa: [30, 100], un: "%", baixo: "Fraca", alto: "Intensa" }
};

////////////////////////////////////////////////////////////////////////
// ILUSTRAÇÕES (SVG)
// Cada função recebe "n", um número de 0 a 1 (0 = vazio, 1 = cheio), e mexe
// no desenho do cartão correspondente.
// setAttribute("nome", valor) muda um atributo do elemento SVG.
// Os textos entre crases `...${variável}...` são TEMPLATE STRINGS: o que está
// dentro de ${ } é calculado e colocado no texto.
const artes = {
  temp(n) {
    const topo = 46 - n * 30; // quanto mais quente, mais alto o mercúrio
    $("merc").setAttribute("y", topo);
    $("merc").setAttribute("height", 48 - topo);
  },

  umid(n) {
    $("agua").setAttribute("y", 56 - n * 50); // a água sobe dentro da gota
  },

  luz(n) {
    const s = 0.7 + n * 0.4; // tamanho dos raios: de 70% a 110%
    $("raios").setAttribute(
      "transform",
      `translate(32 32) scale(${s}) translate(-32 -32)` // escala em torno do centro
    );
    $("halo").setAttribute("fill-opacity", 0.08 + n * 0.35); // brilho ao redor
  },

  solo(n) {
    const s = 0.45 + n * 0.55; // a planta cresce com a umidade
    // O grupo do desenho tem id="plant" no HTML (e não "planta"), para não
    // repetir o id de nenhum outro elemento da página.
    $("plant").setAttribute(
      "transform",
      `translate(32 52) scale(${s}) translate(-32 -52)`
    );
    $("solo-umido").setAttribute("fill-opacity", n); // a terra escurece
  }
};

////////////////////////////////////////////////////////////////////////
// FAIXAS IDEAIS NAS BARRAS
// Desenha a zona colorida de cada barra e o texto "ideal 20–30 °C".
//
// Uma FUNÇÃO só executa quando é CHAMADA. Definir (escrever "function ...")
// não basta: a chamada vem logo abaixo.
function desenharFaixas() {
  // "for (const k in cfg)" percorre as chaves do objeto: temp, umid, solo, luz
  for (const k in cfg) {
    const c = cfg[k]; // atalho para a configuração deste sensor
    const esc = c.max - c.min; // tamanho da escala (50 para temp, 100 para o resto)

    // Posição do início e do fim da zona, de 0 a 1 ao longo da barra.
    // entre01 evita que uma faixa maior que a escala "vaze" da barra.
    const ini = entre01((c.faixa[0] - c.min) / esc);
    const fim = entre01((c.faixa[1] - c.min) / esc);

    // A zona é um <span> posicionado com CSS: "left" é onde começa e
    // "width" é a largura, os dois em porcentagem da barra.
    const zona = $("zona-" + k); // "zona-" + "temp" = "zona-temp"
    zona.style.left = ini * 100 + "%";
    zona.style.width = (fim - ini) * 100 + "%";

    // textContent troca o texto do elemento. O "+" junta pedaços de texto.
    $("faixa-" + k).textContent =
      "ideal " + c.faixa[0] + "–" + c.faixa[1] + " " + c.un;
  }
}

// CHAMA a função (uma vez, ao abrir a página) e coloca todos os desenhos no
// estado vazio, até chegar a primeira leitura.
desenharFaixas();
for (const k in cfg) artes[k](0);

////////////////////////////////////////////////////////////////////////
// MODO DA TELA (normal ou mini)
// O modo "mini" é para a telinha de 320x240 (ou se a URL tiver ?mini).
function ajustarModo() {
  // URLSearchParams lê a parte "?alguma=coisa" do endereço.
  // "||" significa "ou": basta uma das condições ser verdadeira.
  const mini =
    new URLSearchParams(location.search).has("mini") ||
    window.innerWidth <= 340;

  // classList.toggle("mini", condição): liga a classe CSS "mini" no <body>
  // se a condição for verdadeira e desliga se for falsa.
  document.body.classList.toggle("mini", mini);
}

ajustarModo();
// addEventListener("evento", função): roda a função quando o evento acontece.
// Aqui, toda vez que a janela muda de tamanho.
window.addEventListener("resize", ajustarModo);

////////////////////////////////////////////////////////////////////////
// RELÓGIO NO TOPO
function atualizarRelogio() {
  // new Date() é a hora de agora; toLocaleTimeString formata no padrão local.
  $("relogio").textContent = new Date().toLocaleTimeString([], {
    hour: "2-digit",
    minute: "2-digit"
  });
}

atualizarRelogio();
// setInterval(função, ms): repete a função a cada N milissegundos.
setInterval(atualizarRelogio, 1000);

////////////////////////////////////////////////////////////////////////
// STATUS DA CONEXÃO COM A ESP32
// ultimoTs guarda a hora (em milissegundos) da última leitura enviada pela ESP.
// "let" porque o valor muda ao longo do tempo.
let ultimoTs = 0;

function atualizarConexao() {
  if (!ultimoTs) return; // ainda não chegou nenhuma leitura: não faz nada

  // Quantos segundos se passaram desde a última leitura
  const atraso = (Date.now() - ultimoTs) / 1000;

  // Passou de 3 minutos sem leitura? Considera a ESP offline.
  // (a folga existe porque o relógio do PC pode estar diferente do servidor)
  const offline = atraso > 180;

  // dataset.conn escreve o atributo data-conn do <body>, que o CSS usa
  // para mudar as cores conforme o estado.
  document.body.dataset.conn = offline ? "off" : "on";

  // "condição ? se_verdadeiro : se_falso" é o operador ternário,
  // um if/else numa linha só.
  $("status").textContent = offline
    ? "ESP32 offline (última leitura há " + Math.round(atraso) + " s)"
    : "atualizado " + new Date(ultimoTs).toLocaleTimeString();
}

// Reavalia a conexão a cada segundo, mesmo sem dados novos
setInterval(atualizarConexao, 1000);

////////////////////////////////////////////////////////////////////////
// MOSTRAR UMA LEITURA NOS CARTÕES
// Esta função só DESENHA: recebe os dados e atualiza a tela.
// "d" é o objeto de dados, por exemplo { temp: 24, umid: 60, solo: 45, luz: 80 }
function mostrarLeitura(d) {
  for (const k in cfg) {
    const c = cfg[k];
    const v = d[k]; // d["temp"], d["umid"]... (o valor deste sensor)

    // Sensor com erro: a ESP envia null e o Firebase apaga o campo, então o
    // valor chega como undefined. "===" compara valor E tipo (mais seguro que ==).
    if (v === undefined || v === null) {
      $(k).textContent = "--";
      $("card-" + k).classList.remove("ruim"); // tira o destaque de alerta
      $("estado-" + k).textContent = "--";
      continue; // pula para o próximo sensor
    }

    // Posição do valor na barra, de 0 a 1
    const n = entre01((v - c.min) / (c.max - c.min));
    const abaixo = v < c.faixa[0]; // true se estiver abaixo do mínimo ideal
    const acima = v > c.faixa[1];  // true se estiver acima do máximo ideal

    // innerHTML aceita HTML: o número fica grande e a unidade, em <small>
    $(k).innerHTML = `${v}<small>${c.un}</small>`;

    // Liga a classe "ruim" (cor de alerta) se estiver abaixo OU acima da faixa.
    $("card-" + k).classList.toggle("ruim", abaixo || acima);

    // Ternários encadeados: se abaixo, "baixo"; senão, se acima, "alto";
    // senão, "Ideal".
    $("estado-" + k).textContent =
      abaixo ? c.baixo : acima ? c.alto : "Ideal";

    // Move o marcador da barra (left em porcentagem)
    $("marca-" + k).style.left = n * 100 + "%";

    // Atualiza o desenho do cartão. artes[k] escolhe a função certa
    // (artes.temp, artes.umid...) pela chave.
    artes[k](n);
  }
}

////////////////////////////////////////////////////////////////////////
// LEITURA ATUAL (tempo real)
// onValue(ref, função): a função roda uma vez agora e DE NOVO toda vez
// que o valor em "estufa/atual" mudar no banco. É o "tempo real" do Firebase.
// "snap" (snapshot) é uma foto dos dados naquele momento.
//
// IMPORTANTE: o onValue fica solto no arquivo, e NÃO dentro de outra função.
// Se ele ficasse dentro de uma função que ninguém chama, o Firebase nunca
// seria escutado e a tela ficaria parada em "--".
onValue(ref(db, "estufa/atual"), snap => {
  const d = snap.val(); // extrai os dados da foto

  if (!d) return; // caminho vazio: não faz nada

  mostrarLeitura(d);

  // ts é a hora do servidor, gravada pela ESP (campo ".sv": "timestamp")
  ultimoTs = d.ts;

  atualizarConexao();
});

////////////////////////////////////////////////////////////////////////
// HISTÓRICO (tabela das últimas 10 leituras)

// Monta uma célula <td> da tabela. Fica vermelha ("ruim") se estiver fora da faixa.
const celula = (k, d) => {
  const c = cfg[k];

  // Sensor com erro naquele momento: mostra "--"
  if (d[k] === undefined || d[k] === null) return "<td>--</td>";

  const fora = d[k] < c.faixa[0] || d[k] > c.faixa[1];

  // Dentro de ${ }, o ternário escolhe se a classe aparece ou não
  return `<td${fora ? ' class="ruim"' : ""}>${d[k]}</td>`;
};

// query(...) com limitToLast(10) pede só as 10 últimas entradas do histórico.
onValue(
  query(ref(db, "estufa/historico"), limitToLast(10)),
  snap => {
    const linhas = []; // [] é uma lista (array) vazia

    // snap.forEach percorre cada entrada. O Firebase entrega da mais antiga
    // para a mais nova; unshift coloca no INÍCIO da lista, então no fim a
    // mais nova fica em primeiro.
    // Atenção: esta função NÃO pode devolver true (usamos chaves { } e nenhum
    // return), senão o forEach do Firebase para no primeiro item.
    snap.forEach(c => {
      const d = c.val();

      linhas.unshift(
        `<tr><td>${new Date(d.ts).toLocaleTimeString()}</td>${celula("temp", d)}${celula("umid", d)}${celula("solo", d)}${celula("luz", d)}</tr>`
      );
    });

    // .join("") junta todas as linhas num texto só, que vira o conteúdo da tabela
    $("hist").innerHTML = linhas.join("");
  }
);
