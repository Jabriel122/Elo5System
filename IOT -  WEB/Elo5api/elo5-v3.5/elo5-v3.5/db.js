// Banco de dados improvisado em arquivo JSON (data/db.json).
// Serve para o projeto de estudo; para produção troque por um banco de verdade.
// Todas as funções são síncronas e gravam o arquivo inteiro a cada mudança
// (escreve num arquivo temporário e renomeia, para não corromper se cair a luz no meio).

const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const DATA_DIR = process.env.DATA_DIR || path.join(__dirname, 'data');
const DB_FILE = path.join(DATA_DIR, 'db.json');

fs.mkdirSync(DATA_DIR, { recursive: true });

let db = { users: [], config: {} };
let mtimeLido = 0;

function carregar() {
  try {
    db = JSON.parse(fs.readFileSync(DB_FILE, 'utf8'));
    if (!Array.isArray(db.users)) db.users = [];
    if (!db.config || typeof db.config !== 'object') db.config = {};
    // Contas criadas antes dos campos de aprovação/acesso continuam funcionando como antes
    for (const u of db.users) {
      if (typeof u.aprovado !== 'boolean') u.aprovado = true;
      if (typeof u.acessoSala !== 'boolean') u.acessoSala = true;
      if (typeof u.acessoRack !== 'boolean') u.acessoRack = true;
      if (typeof u.emailConfirmado !== 'boolean') u.emailConfirmado = true;
    }
    mtimeLido = fs.statSync(DB_FILE).mtimeMs;
  } catch (erro) {
    // Não apaga nem sobrescreve um arquivo que não conseguiu ler
    console.error('[DB] ' + DB_FILE + ' está corrompido: ' + erro.message);
    process.exit(1);
  }
}

// Se outro processo (ex.: resetar-senha.js) mudou o arquivo, lê de novo antes de usar
function sincronizar() {
  try {
    if (fs.statSync(DB_FILE).mtimeMs !== mtimeLido) carregar();
  } catch (_) { /* arquivo ainda não existe */ }
}

function salvar() {
  const tmp = DB_FILE + '.tmp';
  fs.writeFileSync(tmp, JSON.stringify(db, null, 2), { mode: 0o600 });
  fs.renameSync(tmp, DB_FILE);
  mtimeLido = fs.statSync(DB_FILE).mtimeMs;
}

if (fs.existsSync(DB_FILE)) carregar();

// Código de cadastro que MUDA sozinho a cada JANELA_CODIGO_MS e aparece no painel do
// administrador. Quem não é o primeiro usuário precisa dele para pedir uma conta.
// É calculado (HMAC) a partir de um segredo guardado no db.json, então não precisa ser salvo.
// Vale o código da janela atual e o da anterior (para dar tempo de digitar).
const JANELA_CODIGO_MS = 5 * 60e3;

if (!db.config.segredoCodigo || db.config.codigoCadastro) {
  db.config.segredoCodigo = db.config.segredoCodigo || crypto.randomBytes(32).toString('hex');
  delete db.config.codigoCadastro;   // código fixo da versão anterior
  salvar();
}

function codigoDaJanela(janela) {
  const h = crypto.createHmac('sha256', db.config.segredoCodigo).update(String(janela)).digest();
  return String(h.readUInt32BE(0) % 1000000).padStart(6, '0');
}

function codigoCadastroAtual() {
  sincronizar();
  const janela = Math.floor(Date.now() / JANELA_CODIGO_MS);
  return { valor: codigoDaJanela(janela), expiraEm: (janela + 1) * JANELA_CODIGO_MS, periodoMs: JANELA_CODIGO_MS };
}

function codigoCadastroConfere(informado) {
  sincronizar();
  const alvo = String(informado || '').replace(/\s+/g, '');
  if (!/^\d{6}$/.test(alvo)) return false;
  const janela = Math.floor(Date.now() / JANELA_CODIGO_MS);
  return [janela, janela - 1].some(j => {
    const a = Buffer.from(alvo), b = Buffer.from(codigoDaJanela(j));
    return crypto.timingSafeEqual(a, b);
  });
}

// ---------- Senhas (scrypt, nativo do Node) ----------
function hashSenha(senha) {
  const sal = crypto.randomBytes(16);
  const hash = crypto.scryptSync(senha, sal, 64);
  return 'scrypt$' + sal.toString('hex') + '$' + hash.toString('hex');
}

function conferirSenha(senha, guardada) {
  const partes = String(guardada || '').split('$');
  if (partes.length !== 3 || partes[0] !== 'scrypt') return false;
  const esperado = Buffer.from(partes[2], 'hex');
  const obtido = crypto.scryptSync(senha, Buffer.from(partes[1], 'hex'), esperado.length);
  return crypto.timingSafeEqual(esperado, obtido);
}

// Hash de uma senha qualquer, usado para gastar o mesmo tempo quando o e-mail não existe
const HASH_FALSO = hashSenha(crypto.randomBytes(8).toString('hex'));

// ---------- Usuários ----------
const normEmail = e => String(e || '').trim().toLowerCase();

function acharPorEmail(email) {
  sincronizar();
  const alvo = normEmail(email);
  return db.users.find(u => u.email === alvo) || null;
}

function acharPorId(id) {
  sincronizar();
  return db.users.find(u => u.id === id) || null;
}

function acharPorCartao(uid) {
  sincronizar();
  return uid ? db.users.find(u => u.cartaoUid === uid) || null : null;
}

function totalUsuarios() {
  sincronizar();
  return db.users.length;
}

// Dados que podem ir para o navegador (nunca a senha)
function publico(u) {
  return {
    id: u.id, nome: u.nome, email: u.email, matricula: u.matricula, cartaoUid: u.cartaoUid,
    admin: u.admin, aprovado: u.aprovado, emailConfirmado: u.emailConfirmado,
    acessoSala: u.acessoSala, acessoRack: u.acessoRack, criadoEm: u.criadoEm
  };
}

function listarUsuarios() {
  sincronizar();
  return db.users.map(publico);
}

function criarUsuario({ nome, email, matricula, cartaoUid, senha, exigirConfirmacaoEmail }) {
  sincronizar();
  const primeiro = db.users.length === 0;   // o primeiro cadastro é o administrador, já liberado
  const usuario = {
    id: crypto.randomUUID(),
    nome,
    email: normEmail(email),
    matricula: matricula || null,
    cartaoUid: cartaoUid || null,
    senhaHash: hashSenha(senha),
    admin: primeiro,
    // os demais ficam esperando o administrador aprovar e liberar sala/rack
    aprovado: primeiro,
    // o administrador não precisa confirmar e-mail; os demais só se o envio de e-mail estiver ligado
    emailConfirmado: primeiro || !exigirConfirmacaoEmail,
    acessoSala: primeiro,
    acessoRack: primeiro,
    criadoEm: new Date().toISOString()
  };
  db.users.push(usuario);
  salvar();
  return usuario;
}

function trocarSenha(email, novaSenha) {
  sincronizar();
  const u = acharPorEmail(email);
  if (!u) return false;
  u.senhaHash = hashSenha(novaSenha);
  salvar();
  return true;
}

// ---------- Confirmação de e-mail ----------
// O link enviado leva um código aleatório; no banco fica só o hash dele.
const VALIDADE_TOKEN_MS = 24 * 3600e3;
const hashToken = t => crypto.createHash('sha256').update(String(t)).digest('hex');

// Gera um código novo (o anterior deixa de valer) e devolve o texto que vai no link
function novoTokenConfirmacao(id) {
  sincronizar();
  const u = db.users.find(x => x.id === id);
  if (!u) return null;
  const token = crypto.randomBytes(32).toString('hex');
  u.tokenConfirmacao = hashToken(token);
  u.tokenConfirmacaoExpira = Date.now() + VALIDADE_TOKEN_MS;
  u.ultimoEnvioConfirmacao = Date.now();
  salvar();
  return token;
}

// Marca o e-mail como confirmado se o código existir e não tiver vencido (uso único)
function confirmarEmail(token) {
  sincronizar();
  const h = hashToken(token);
  const u = db.users.find(x => x.tokenConfirmacao && x.tokenConfirmacao === h);
  if (!u || u.tokenConfirmacaoExpira < Date.now()) return null;
  u.emailConfirmado = true;
  delete u.tokenConfirmacao;
  delete u.tokenConfirmacaoExpira;
  salvar();
  return publico(u);
}

// Passou tempo suficiente desde o último e-mail? (evita disparar vários seguidos)
function podeReenviar(u, esperaMs) {
  return !u.ultimoEnvioConfirmacao || Date.now() - u.ultimoEnvioConfirmacao >= esperaMs;
}

const CAMPOS_BOOL = ['aprovado', 'acessoSala', 'acessoRack'];

// Muda aprovação / acesso à sala / acesso ao rack. Retorna o usuário atualizado ou null.
function atualizarUsuario(id, campos) {
  sincronizar();
  const u = db.users.find(x => x.id === id);
  if (!u) return null;
  for (const c of CAMPOS_BOOL) if (typeof campos[c] === 'boolean') u[c] = campos[c];
  if (!u.aprovado) { u.acessoSala = false; u.acessoRack = false; }   // sem aprovação não tem acesso
  salvar();
  return publico(u);
}

function excluirUsuario(id) {
  sincronizar();
  const i = db.users.findIndex(x => x.id === id);
  if (i < 0) return false;
  db.users.splice(i, 1);
  salvar();
  return true;
}

module.exports = {
  DB_FILE, novoTokenConfirmacao, confirmarEmail, podeReenviar, codigoCadastroAtual, codigoCadastroConfere, listarUsuarios, atualizarUsuario, excluirUsuario, hashSenha, conferirSenha, HASH_FALSO,
  acharPorEmail, acharPorId, acharPorCartao, totalUsuarios, criarUsuario, trocarSenha, publico
};
