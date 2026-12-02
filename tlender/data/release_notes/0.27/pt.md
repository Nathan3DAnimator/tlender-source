# Tlender 0.27
@date 2026-11-14
@summary Materiais de qualquer tipo com uma biblioteca e camadas, novos shaders (Toon, Metálico, Refração, película fina, dispersão), várias cenas no arquivo, portais entre cenas e MCP para ligar o Tlender a uma IA.

Estas são as notas da versão 0.27: materiais mais completos e mais fáceis de criar, várias cenas no mesmo arquivo com
portais entre elas e a ligação com assistentes de IA.

## Novos shaders {#shaders}
@kind novo
Toon BSDF, Metálico (com a cor da borda F82 ou um metal físico de verdade) e Refração. O Vidro ganhou anisotropia e
película fina (o arco-íris de bolha de sabão e de lente com tratamento), o Principled ganhou dispersão (o arco-íris do
diamante) e a Camada de shader empilha materiais como no MaterialX. Funcionam nos três renderizadores, e quem não usa
não fica mais lento.

## Biblioteca de materiais {#mat-library}
@kind novo
Materiais prontos com miniatura e busca (metais, vidro, pele, tecido, toon e outros): um clique põe o material no objeto
ou como uma camada por cima do material atual.

## Materiais em camadas {#mat-layers}
@kind novo
Monte um material como uma pilha de camadas com máscaras, como no Substance: o Tlender gera os nodes por baixo, que
continuam editáveis no Shader Editor.

## Parâmetros e instâncias de material {#mat-instances}
@kind novo
Exponha os valores que importam de um material e crie instâncias dele: variações que seguem o material base sem duplicar
os nodes. Arrastar uma imagem para o editor cria o node de textura certo, e cada entrada tem uma dica explicando o que
faz.

## Várias cenas no arquivo {#scenes}
@kind novo
Crie cenas novas, copie as configurações, faça uma Cópia ligada (os mesmos objetos) ou uma Cópia inteira e troque pelo
seletor no topo. A cena que não está à vista não calcula nem ocupa a placa de vídeo, então não pesa. Cada cena tem as
suas View Layers, e as cenas vão e voltam no .blend.

## Cena dentro de cena {#scene-embed}
@kind novo
Incorpore uma cena na outra como uma sobreposição (uma interface por cima), como shadow catcher para compor, ou como uma
instância com transformação.

## Portais entre cenas {#portals}
@kind novo
Um portal liga duas cenas por uma superfície de qualquer forma, que existe dos dois lados. Pelo portal se vê a outra
cena no Ray Tracing, no Render X e no Tempo real; um objeto que atravessa aparece cortado dos dois lados, sem salto; e a
câmera da vista passa de uma cena para a outra. Por enquanto, a física de um objeto não continua simulando depois de
atravessar.

## Ligação com IA (MCP) {#mcp}
@kind novo
Em Preferências > IA, o Tlender pode receber um assistente de IA pelo MCP: ele lê a cena, cria e edita objetos e
materiais, roda comandos e renderiza para ver o resultado. Vem desligado; só aceita ligações do próprio computador, com
uma chave; você escolhe se a IA só lê ou também edita, e cada ação dela entra no desfazer. Uma referência da API gerada
do próprio programa ajuda a IA a achar o comando certo de primeira.
