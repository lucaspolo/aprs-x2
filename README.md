# APRS X2

App de APRS para o **Baofeng UV-5R Mini** com o firmware [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini).
É o app APRS 1.6 do projeto [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps) com um receptor próprio, feito para
decodificar os pacotes que o app original ouve, mas não mostra na tela.

Ele tem outro nome, então pode ficar instalado junto com o original para comparar.

> **Experimental.** Já decodificou pacotes no ar em um rádio com chip NRF, mas a taxa de acerto ainda foi pouco medida.
> A transmissão usa o mesmo código do app original e só foi testada em emulador nesta versão.

## O que muda

- **Duas leituras por bit.** O modem do chip BK4819 não acompanha o ritmo dos bits, então uma leitura só cai muitas vezes na borda
  entre dois bits. O app lê o dobro de vezes, decodifica as duas sequências e fica com a que passa na verificação (FCS).
- **Correção de um bit errado**, aceita só se o resultado ainda parecer um pacote APRS.
- **Pela duração de cada tom, também.** Com alguns transmissores, cada trecho de um tom com 2 bits ou mais sai do modem uma
  leitura mais curto, e isso tira as duas sequências de leitura do passo. Outras duas sequências contam os bits pela
  duração de cada trecho, arredondando para cima um tom numa e o outro tom na outra.
- **Quatro ordens de bits ao mesmo tempo**, porque a ordem em que o chip entrega os dados só foi medida em rádios NRFB.
- **Recepção retomada na hora** depois que a tela é redesenhada.
- **Contador** `bons/reconhecidos` no canto superior direito e nível do sinal em `DBM` no rodapé.
- **Tela sem pausas longas.** A lista redesenha só as linhas que mudaram, e espera o squelch fechar e o pacote terminar.
  Até a 1.2, ela era redesenhada inteira a cada segundo, em cerca de 115 ms, mais do que a fila do modem aguenta
  (53 ms com duas leituras por bit, 107 ms com uma). Os pacotes perdiam bits em todos os modos.

## Instalar

Precisa do firmware 1.0.26, do cabo de programação e do Chrome ou Edge.

1. Abra a [página Apps com o link deste repositório](https://megathelegend.github.io/Open-UV5R-Mini/remote.html?add=lucaspolo/aprs-x2#apps)
   e conecte o rádio.
2. Em **Apps from other people**, confira se o campo tem `lucaspolo/aprs-x2` e clique em **Add**.
3. Marque **I understand** e clique em **Install** no cartão do APRS X2.
4. **Solte o cabo do rádio** antes de usar.

Quando sair uma versão nova, clique em **Sync** e depois em **Update** no mesmo lugar.

Se preferir um arquivo, baixe o [`APRS-X2.app.txt`](APRS-X2.app.txt) e abra-o em **Open files** na
[página Make](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make).

⚠️ O cabo conectado atrapalha a recepção. No rádio testado, o ruído em 145.570 MHz era de -71 dBm com o cabo e ficou abaixo de
-100 dBm sem ele.

## Usar

1. Abra o **APRS X2** e aperte `*` para as configurações.
2. Em `REGION`, escolha a sua região. No Brasil é `BR 145.570`. A frequência é guardada separada da do app original.
3. O indicativo, a posição e o beacon são os mesmos do app original. Com `BEACON` ligado, o app **transmite**.

A tecla `0` troca o modo de recepção e zera o contador:

| Modo | O que é |
| --- | --- |
| `1200/2200 X2` | Padrão. Os tons do APRS, com o receptor deste app |
| `1200/2400 X2` | Outro modo do modem, com os filtros de áudio do PR 103. O som fica quase mudo |
| `1200/2200` e `1200/2400` | Os do firmware, iguais aos do app original |

## Resultados até agora

| Onde | Resultado |
| --- | --- |
| Rádio NRF, sem o cabo | 2 pacotes bons de 5 reconhecidos |
| UV-5R Mini NRFB, Retevis com OpenGD77 a poucos metros (-60 dBm), versão 1.4 | 5 de 5 beacons no `1200/2200 X2` |
| O mesmo, versão 1.3 | `1200/2200 X2`: 0 de 1. `1200/2200`: 1 de 1. A gravação da 1.4 tocada no receptor da 1.3: 0 de 5 |
| O mesmo, versão 1.2 | Perdia pacotes nos dois modos: a tela travava a recepção |
| Simulação no PC, sinal limpo | 100 de 100 no `1200/2200 X2` |
| Simulação no PC, 10 dB de sinal/ruído | 93 de 100 no `1200/2200 X2` |
| Simulação, 30 minutos só de ruído | Nenhum pacote falso |

Para testar com um rádio com OpenGD77: no modo de beacon pelo PTT, ele só manda o beacon depois do intervalo configurado
(no rádio testado, cerca de 1 minuto); os outros apertos saem só com a portadora. Espere mais que o intervalo entre um beacon e outro.

A simulação é um modelo do modem, não o chip real. Se você testar no seu rádio, abra uma issue com o modelo (NRF ou NRFB), o modo e
o contador.

## Limitações

- Com sinal muito fraco, a correção de bits pode, raramente, aceitar um pacote com caracteres trocados.
- O modo `1200/2400 X2` ainda não foi testado no ar.

## Desenvolver

O [mise](https://mise.jdx.dev) instala a versão certa do Node. Também são necessários um compilador C e um clone do
[Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) ao lado desta pasta, ou indicado em `FIRMWARE`.

```bash
mise install
make test   # simula a recepção no PC
make pack   # gera de novo o APRS-X2.app.txt a partir de src/
make test FIRMWARE=/outro/caminho/Open-UV5R-Mini
```

| Arquivo | O que tem |
| --- | --- |
| `src/aprs_rx.c` | O receptor novo |
| `src/aprs.c`, `src/aprs_pkt.c` | O app APRS 1.6, adaptado para usá-lo |
| `test/` | O modelo do modem e a simulação |
| `tools/pack.mjs` | Junta `src/` no arquivo de instalação |

A cada mudança em `src/`, aumente `version` no `manifest.json` e rode `make pack`. Sem isso, o site não oferece a atualização a quem já
instalou.

O primeiro commit é o app original sem alterações. Compare com ele para ver tudo o que mudou.

## Créditos

- **MegaTheLEGEND e colaboradores**: o app APRS original, do [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps),
  e o firmware [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini).
- **[@jpontius](https://github.com/jpontius) (KD8IAY)**: o método das duas leituras por bit, descrito na
  [issue 164](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/issues/164) e usado no
  [TNC BLE](https://github.com/jpontius/uv5r-mini-apps).
- **[@mjrsnyder](https://github.com/mjrsnyder)**: o modo e os filtros do `1200/2400 X2`, do
  [PR 103](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/103).

## Licença

A mesma do projeto original: MIT com Commons Clause e condição de crédito. Você pode usar, alterar e compartilhar, mas não vender.
Veja [LICENSE.md](LICENSE.md).
