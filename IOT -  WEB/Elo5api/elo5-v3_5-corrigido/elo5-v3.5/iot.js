// Único arquivo que conhece o formato das mensagens do IoT (os dois ESP32 do projeto).
// Para trocar o IoT por outro, é só reescrever este arquivo: o resto do site recebe
// eventos já traduzidos e não sabe nada de tópicos nem de JSON dos ESPs.
//
// ESP da PORTA DA SALA (iot/porta-sala):
//   publica   <base>/nfc/eventos        {"cartao_uid":"AA:BB:CC:DD","botao_saida":true}  (cada campo só quando acontece)
//   escuta    <base>/nfc/resposta       {"uid":"AA:BB:CC:DD","permitido":true}
// ESP do RACK (iot/rack):
//   publica   <base>/sensores/dados     {"porta_aberta":..,"distancia_cm":..,"pir_movimento":..,"temperatura_c":..,"umidade_pct":..}
//   publica   <base>/nfc/rack/eventos   {"cartao_uid":"AA:BB:CC:DD"}
//   escuta    <base>/nfc/rack/resposta  {"uid":"AA:BB:CC:DD","permitido":true}
//   escuta    <base>/rack/buzzer        {"modo":"nenhum"|"aviso"|"movimento"}

const BASE = process.env.TOPIC_BASE || 'elo5-system';

const TOPICOS = {
  base: BASE,
  sensores: BASE + '/sensores/dados',
  salaEventos: BASE + '/nfc/eventos',
  salaResposta: BASE + '/nfc/resposta',
  rackEventos: BASE + '/nfc/rack/eventos',
  rackResposta: BASE + '/nfc/rack/resposta',
  buzzer: BASE + '/rack/buzzer'
};

const UID_VALIDO = /^[0-9A-F]{2}(:[0-9A-F]{2}){3,9}$/;

function uidDe(valor) {
  const v = typeof valor === 'string' ? valor.trim().toUpperCase() : '';
  return UID_VALIDO.test(v) ? v : null;
}

const numeroOuNulo = v => (typeof v === 'number' && Number.isFinite(v) ? v : null);

// Mensagem recebida -> evento do site, ou null se não for de um tópico nosso / não for válida.
//   { tipo: 'sensores', leituras: {...} }            só os campos que vieram
//   { tipo: 'sala', uid: 'AA:..'|null, botaoSaida }  porta da sala: cartão e/ou botão de saída
//   { tipo: 'rack_cartao', uid }                     leitor NFC do rack
function interpretar(topico, texto) {
  if (topico !== TOPICOS.sensores && topico !== TOPICOS.salaEventos && topico !== TOPICOS.rackEventos) return null;

  let d;
  try { d = JSON.parse(texto); } catch (_) { return null; }
  if (d === null || typeof d !== 'object' || Array.isArray(d)) return null;

  if (topico === TOPICOS.sensores) {
    const l = {};
    if (typeof d.porta_aberta === 'boolean') l.porta_aberta = d.porta_aberta;
    if (typeof d.pir_movimento === 'boolean') l.pir_movimento = d.pir_movimento;
    if ('distancia_cm' in d) l.distancia_cm = numeroOuNulo(d.distancia_cm);
    if ('temperatura_c' in d) l.temperatura_c = numeroOuNulo(d.temperatura_c);
    if ('umidade_pct' in d) l.umidade_pct = numeroOuNulo(d.umidade_pct);
    return { tipo: 'sensores', leituras: l };
  }

  if (topico === TOPICOS.salaEventos) {
    const uid = uidDe(d.cartao_uid);
    const botaoSaida = d.botao_saida === true;
    return uid || botaoSaida ? { tipo: 'sala', uid, botaoSaida } : null;
  }

  const uid = uidDe(d.cartao_uid);
  return uid ? { tipo: 'rack_cartao', uid } : null;
}

// Resposta ao leitor: acende o LED verde (permitido) ou o vermelho (negado)
function montarResposta(uid, permitido) {
  return JSON.stringify({ uid, permitido: permitido === true });
}

// Comando do buzzer do rack. modo: 'nenhum' | 'aviso' | 'movimento'
function montarBuzzer(modo) {
  return JSON.stringify({ modo });
}

module.exports = { TOPICOS, interpretar, montarResposta, montarBuzzer };
