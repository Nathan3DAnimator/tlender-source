# Tlender 0.49
@date 2026-11-27
@summary Rotoscopia mais simples e rápida, menos tropeços para quem começa, extensões, tutorial com exemplos e correções na troca de arquivos.

Estas são as notas da versão 0.49, com o que mudou desde a 0.48.

## Aba Recortar guiada {#recortar}
@kind melhoria
A rotoscopia ganhou a aba **Recortar**, com cinco passos marcados conforme você avança: abrir o vídeo, marcar com
pins, propagar, escolher a qualidade e usar o resultado. Abrir o vídeo já leva aos pins. Clique no que fica e use o
botão direito no que sai. A caixa não apaga mais os pins. A qualidade virou só **Rápida**, **Boa** ou **Máxima**, e o
**Plano na câmera** fica no próprio editor.

## Rotoscopia mais rápida {#rapida}
@kind desempenho
Com o SAM 2 instalado, o clique num pin responde em cerca de 0,1 s depois que o quadro já foi preparado. O recorte do
vídeo roda sem parar a interface: primeiro uma prévia que já mostra o resultado e depois, nas qualidades Boa e Máxima,
a borda fina. Há **Cancelar** (ou Esc) no painel, e repropagar para sozinho quando o resultado já não muda.

## Exportar recorte {#exportar}
@kind melhoria
A exportação (com opção de PNG RGBA de 16 bits) não trava mais a tela, tem progresso e Cancelar. O intervalo segue o
vídeo, um aviso aparece se faltar recortar algum quadro e, no fim, o painel diz onde gravou, com o botão
**Abrir a pasta**.

## Menos tropeços para quem começa {#facilidade}
@kind melhoria
- A aba Render diz quantos quadros serão gravados e onde, com o botão **Gravar um vídeo MP4**. Pelo menu, renderizar
  a animação agora pede confirmação com esse resumo; o Ctrl+F12 continua começando direto.
- Ao terminar, a janela de render mostra o que foi gravado e tem **Abrir a pasta**.
- Se os pesos automáticos falham, a mensagem diz o motivo (por exemplo, nenhum osso com Deformar).
- No Ctrl+P com a ordem de seleção trocada, as opções de deformar aparecem desativadas, com a ordem certa escrita.
- O menu da linha do tempo ganhou **Extrapolação**, para repetir um ciclo de animação.

## Scripts, linha de comando e IA (MCP) {#automacao}
@kind melhoria
- `tlender.exe --python script.py [cena.tlend]` roda um script Python sem abrir a janela. O `--help` agora mostra
  `--python` e `--video`.
- Por script ou MCP dá para criar e excluir ossos, parentear com pesos, pesar vértices, posar ossos, mudar cor, metal
  e rugosidade de materiais, ajustar o render, ligar o sombreamento suave e repetir curvas em ciclo.
- Pelo MCP, agora se consegue sair do Modo Edição; várias ações de tecla na mesma chamada entram numa fila em vez de
  se perderem.

## Extensões e exemplos de script {#extensoes}
@kind novo
Em **Preferências > Extensões** dá para instalar extensões em Python de um .zip ou de uma pasta. Instalar não executa
nada: a extensão chega desligada e só roda depois que você a liga e confirma o aviso. **Uma extensão ligada não tem
isolamento: ela tem o mesmo acesso que você ao computador.** Ligue só o que vem de quem você confia; o Tlender não
confere o código.

O Editor de texto ganhou o botão **Exemplos**, com scripts prontos que abrem como cópia, e os painéis feitos por
script ganharam deslizantes, campos de número e de texto, caixas de marcar e listas de escolha. Os scripts usam o
Python instalado no computador.

## Primeiros passos, imagens no manual e projetos de exemplo {#aprender}
@kind novo
O manual ganhou o tutorial **Primeiros passos** (modelar, material, rig, animação e vídeo), capturas do programa e
links entre as páginas. A tela de abertura tem a área **Aprender**, com o tutorial e dois projetos de exemplo (uma
caneca e uma bola quicando). Eles abrem sem nome, para você salvar a sua cópia.

## Troca com outros programas {#pipeline}
@kind correcao
- Alembic: ao exportar, a animação de shape keys numa malha sem armature não se perde mais.
- glTF: ao importar, a animação das shape keys de uma malha com armature não é mais descartada.
- Materiais com um fator multiplicando a textura (comum em glTF) mantêm a textura ao exportar para outros formatos;
  o fator em si não vai junto.

## Correções {#correcoes}
@kind correcao
O recorte fino da rotoscopia podia travar no meio do vídeo sem poder cancelar. O clique que fecha a tela inicial não
vira mais um pin. A interpolação das chaves informada pelo MCP vinha com os nomes trocados. Corrigidos também um erro
de uso da Vulkan no DLSS, outro ao encerrar a linha de comando e traduções da rotoscopia.
