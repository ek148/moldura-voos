# Moldura de voos: firmware

Para a placa **Guition JC8048W550** (ESP32-S3 e ecrã de 5", 800x480, 16 MB flash, 8 MB PSRAM), com ou sem toque. O mesmo firmware serve as duas: ao arrancar, vê se há toque.

A moldura é independente: lê a escala do Google Calendar ou do calendário da Apple (iCloud), segue o avião pela adsb.lol (rotas dos indicativos: adsbdb.com) e desenha o mapa. Não tem mensalidade.

## Gravar na placa (uma vez, no PC)

1. Instala o [VS Code](https://code.visualstudio.com) e a extensão **PlatformIO IDE**.
2. Põe a pasta num caminho curto e sem acentos, como `C:\moldura`, e abre-a. A primeira compilação descarrega as ferramentas e compila também as bibliotecas do ESP32: pode demorar meia hora ou mais. As seguintes são rápidas.
3. Liga um cabo USB-C **com dados** e carrega na seta **Upload**, em baixo.
4. Se a porta não aparecer no Windows, instala o driver do **CH340**. Se houver mais placas ligadas ao PC, desliga-as ou acrescenta `upload_port = COM5` (com a tua porta) ao `platformio.ini`.

Sem compilar: grava o `moldura-completa.bin` da última versão em `0x0` com <https://espressif.github.io/esptool-js/>. Apaga as definições da placa.

## Primeiro arranque

**Com toque:** Wi-Fi no ecrã, depois um código QR para colar o link do calendário no telemóvel, teste e brilho.

**Sem toque:** a moldura cria a sua própria rede e mostra um código QR. No telemóvel, escolhes o Wi-Fi de casa e colas o link. O teste e o mapa seguem sozinhos.

O ESP32 só vê redes de 2,4 GHz.

## No dia a dia

- **Com toque:** um toque mostra os próximos voos e as definições. Um toque longo relê a escala.
- **Sem toque:** os próximos voos aparecem de vez em quando, exceto durante o voo.
- **Botão BOOT, atrás:** toque curto abre a configuração (versão sem toque). Carregar 10 segundos repõe de fábrica (as duas).
- **Brilho:** o ecrã nunca apaga. Fica no mínimo e acende 1 minuto quando o avião descola ou aterra, ao tocar no ecrã, ao carregar no botão e ao ligar à corrente. Os dois brilhos mudam-se nas definições ou, sem toque, na página do telemóvel.
- Com o ecrã no mínimo, o primeiro toque (ou carregar no botão) só acende.
- Relê a escala a cada 5 min (15 se o calendário for pesado), à hora de report e 30 min depois de aterrar.
- As horas são sempre as de Lisboa.

## Escala

- Relê o calendário a cada 5 minutos, e logo que se abre a lista de próximos serviços.
- Mostra voos e standbys (códigos com `SB`); outros serviços aparecem como "Serviço XYZ". As folgas não entram na lista.
- Só lê **um** calendário. O eCrew tem de exportar sempre para esse.

## Atualizar com um toque

Funciona quando o programa é compilado pelo GitHub (`.github/workflows/firmware.yml`). O projeto tem de ser público, porque a moldura vai buscar os ficheiros sem conta. Não há nele passwords, links nem escala: isso fica só na moldura.

1. Muda o número em `src/version.h` e envia para o GitHub. Ele compila e publica a versão.
2. Na moldura: **Definições → Update**. Procura, instala e reinicia sozinha. Também o faz de noite, entre as 3h e as 5h, se estiver ligada e sem voos (desliga-se no mesmo ecrã).

Para compilar no PC e continuar a receber versões novas, cria `src/repo.h` com `#define UPDATE_REPO "conta/projeto"`.

## Atualizar por Wi-Fi, a partir do PC

1. Muda o número em `src/version.h` e faz **Build**.
2. Na moldura: **Definições → Update**. (Sem toque: botão BOOT, liga-te à rede da moldura e escolhe "Atualizar o programa".)
3. No PC, na mesma rede, abre o endereço que aparece, escreve o código e escolhe `.pio/build/moldura/firmware.bin`.

A versão nova grava-se ao lado da antiga e só troca depois de verificada. Se não chegar a trabalhar 45 segundos em 2 arranques, a moldura volta à anterior. Isto não cobre uma versão que falhe antes de o programa começar. Nesse caso, grava por USB.

## De onde vêm as posições

- **adsb.lol**, por omissão: rede comunitária, grátis, sem chave, licença ODbL 1.0. O limite sem chave é de 500 pedidos por dia. A 90 s, dá para cerca de 12 h de voo.
  - Onde não há recetores, a posição é estimada e o ecrã diz "Posição aproximada". Se não houver sinal no destino, diz "já deve estar em".
  - O avião procura-se pela **matrícula** que vem na escala. Numa troca de avião à última hora, procura entre os aviões da easyJet que saem do aeroporto e confirma a rota pelo indicativo (adsbdb.com).
- **Flightradar24**, opcional: quem tiver um token seu da API paga pode usá-lo. Não partilhes o teu token.

## Segurança

- O link do calendário, o token e a password do Wi-Fi ficam gravados na placa, sem cifra. Antes de a dares a alguém, repõe de fábrica.
- A rede da moldura tem password (WPA2), muda a cada configuração e desliga-se no fim.
- Os nomes da tripulação e o resto do calendário são ignorados.

## Estado

| | |
|---|---|
| Testado no PC | Escala, seguimento com as duas fontes, atrasos, falta de sinal, corte de luz, todos os ecrãs, página do telemóvel |
| Testado na placa | Gravação, ecrã, toque, Wi-Fi, Google Calendar, voos reais pela adsb.lol, Update por Wi-Fi |
| Por testar na placa | Calendário da Apple, update automático de noite, versão sem toque |

Imagem de pernas para o ar dentro da caixa: põe `FLIP = true` em `src/board.cpp`.

## Pastas

- `src/core/`: escala, seguimento e mapa · `src/ui.cpp`: ecrãs · `src/net.cpp`: rede e configuração · `src/board.cpp`: placa

Fontes B612 (OFL). Mapa Natural Earth (domínio público). Aeroportos airportsdata (MIT). Posições adsb.lol (ODbL 1.0).
