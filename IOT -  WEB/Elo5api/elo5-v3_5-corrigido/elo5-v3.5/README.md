# ELO5 SYSTEM

Monitoramento de rack com site (Node.js + Express), MQTT e dois ESP32 simulados no Wokwi.

## Estrutura

```
elo5-v3/
├── README.md                 este arquivo
├── docs/                     DOCUMENTAÇÃO
│   ├── mqtt-topicos.md       tópicos e mensagens entre ESPs e site
│   └── referencia/           código completo dos dois ESPs num arquivo só (consulta)
├── iot/                      CÓDIGO DOS ESPs (um projeto Wokwi por pasta)
│   ├── porta-sala/           sketch.ino + libraries.txt
│   └── rack/                 sketch.ino + libraries.txt
├── public/                   páginas do site (login, cadastro, painel, admin, câmera)
├── server.js                 servidor: login, painel admin, regras de acesso, API
├── iot.js                    único arquivo que conhece o formato do IoT
├── db.js                     banco de dados em JSON (data/db.json)
├── email.js                  e-mail de confirmação de cadastro
├── resetar-senha.js          redefine a senha de um usuário
├── Dockerfile / docker-compose.yml / .env.example
```

## Como subir o site

1. Copie `.env.example` para `.env` e preencha `BASE_URL` e `SMTP_*` (sem eles, a confirmação por e-mail fica desligada).
2. `docker compose up -d --build`
3. Abra o site e faça o primeiro cadastro: ele vira administrador e o cartão informado tem acesso total.

Redefinir senha: `docker compose exec elo5 node resetar-senha.js email@exemplo.com NovaSenha123`

## Como funciona o acesso

- Quem se cadastra confirma o e-mail e depois o administrador aprova no painel (chaves **Sala** e **Rack** por pessoa).
- O **site decide** se um cartão passa: o ESP pergunta, o site responde. Sem resposta em 3 s, o cartão é negado.
- O rack é a segunda verificação: só abre para quem já passou pela porta da sala.

## Câmera

- **IP Webcam (celular):** instale o app, toque em "Iniciar servidor" e coloque o endereço que ele mostra em `IPWEBCAM_URL` no `.env` (ex.: `http://192.168.0.50:8080`). Celular e servidor na mesma rede. A página da câmera tenta o celular primeiro.
- **Reserva:** se o IP Webcam não responder, a página usa a webcam do computador. Os dois botões abaixo do visor trocam de fonte.
- **Teclas escondidas** (na página da câmera): `L` registra "APROVADO" e `K` registra "REJEITADO" nos logs.

## Buzzer do rack (iot/rack)

- **Aviso (bip curto a cada 3 s):** porta do rack aberta com a sala vazia, ou pessoa que saiu e deixou aberta.
- **Movimento (tom médio, quase contínuo):** PIR ativo por 5 s seguidos sem nenhum cartão passado.
- Só com o sistema armado; o alarme crítico (invasão/emergência) tem prioridade e a manutenção autorizada fica em silêncio.

## Wokwi

Crie um projeto ESP32 para cada pasta de `iot/`, cole o `sketch.ino` e o `libraries.txt`.
O `diagram.json` de cada ESP não está aqui: use o do seu colega (o código usa OLED SSD1306, RTC, servo,
LED RGB, buzzer, MFRC522 e, no rack, DHT22, PIR, ultrassônico, sensor de chão molhado e LDR).

## Avisos

- O broker público (`broker.emqx.io`) não tem senha: para uso real, use um broker próprio.
- Se o site ou a internet cair, a porta e o rack negam todos os cartões.
- O firmware alterado ainda não foi compilado nem rodado no Wokwi.
