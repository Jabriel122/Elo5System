// Envio do e-mail de confirmação de cadastro (via SMTP, com a biblioteca nodemailer).
//
// Variáveis de ambiente (veja .env.example):
//   SMTP_HOST, SMTP_PORT, SMTP_SECURE (true para a porta 465), SMTP_USER, SMTP_PASS, SMTP_FROM
//   BASE_URL  endereço público do site (ex.: http://192.168.0.10). Vai no link do e-mail.
//
// Sem SMTP_HOST e BASE_URL o recurso fica DESLIGADO: as contas novas não precisam confirmar e-mail.

const SMTP_HOST = (process.env.SMTP_HOST || '').trim();
const BASE_URL = (process.env.BASE_URL || '').trim().replace(/\/+$/, '');

const ativo = SMTP_HOST !== '' && /^https?:\/\/[^\s/]+/i.test(BASE_URL);

let transporte = null;
function obterTransporte() {
  if (!transporte) {
    const nodemailer = require('nodemailer');
    const porta = parseInt(process.env.SMTP_PORT, 10) || 587;
    transporte = nodemailer.createTransport({
      host: SMTP_HOST,
      port: porta,
      secure: String(process.env.SMTP_SECURE || '').toLowerCase() === 'true' || porta === 465,
      auth: process.env.SMTP_USER ? { user: process.env.SMTP_USER, pass: process.env.SMTP_PASS || '' } : undefined,
      connectionTimeout: 10000,
      greetingTimeout: 10000,
      socketTimeout: 15000
    });
  }
  return transporte;
}

const esc = t => String(t).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

// Retorna true se o servidor SMTP aceitou a mensagem
async function enviarConfirmacao({ nome, email, token }) {
  if (!ativo) return false;
  const link = `${BASE_URL}/api/auth/confirmar?token=${token}`;
  const remetente = process.env.SMTP_FROM || process.env.SMTP_USER || 'elo5-system@localhost';

  try {
    await obterTransporte().sendMail({
      from: remetente,
      to: email,
      subject: 'ELO5 SYSTEM - confirme o seu e-mail',
      text:
        `Olá, ${nome}!\n\n` +
        `Recebemos um pedido de cadastro no ELO5 SYSTEM com este e-mail.\n` +
        `Para confirmar que ele é seu, abra o link abaixo (vale por 24 horas):\n\n${link}\n\n` +
        `Depois da confirmação, o administrador ainda precisa aprovar a sua conta.\n` +
        `Se não foi você, ignore esta mensagem.\n`,
      html:
        `<p>Olá, <strong>${esc(nome)}</strong>!</p>` +
        `<p>Recebemos um pedido de cadastro no <strong>ELO5 SYSTEM</strong> com este e-mail.<br>` +
        `Para confirmar que ele é seu, clique no botão (vale por 24 horas):</p>` +
        `<p><a href="${esc(link)}" style="display:inline-block;padding:10px 18px;background:#13b887;color:#fff;border-radius:4px;text-decoration:none;font-weight:bold">Confirmar e-mail</a></p>` +
        `<p style="color:#666;font-size:13px">Ou copie este endereço no navegador:<br>${esc(link)}</p>` +
        `<p style="color:#666;font-size:13px">Depois da confirmação, o administrador ainda precisa aprovar a sua conta.<br>Se não foi você, ignore esta mensagem.</p>`
    });
    return true;
  } catch (erro) {
    console.error('[EMAIL] Falha ao enviar para ' + email + ': ' + erro.message);
    return false;
  }
}

module.exports = { ativo, enviarConfirmacao };
