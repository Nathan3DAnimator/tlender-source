# Tlender Mobile 0.32
@date 2026-12-01
@summary Grease Pencil para desenhar e animar em 2D com o dedo ou a caneta, grupos de nós e Pointiness, e correções.

Estas são as notas da versão 0.32 do Tlender Mobile, com o que mudou desde a 0.31.

## Atenção: formato de arquivo novo {#formato}
@kind melhoria
> Os arquivos .tlend salvos nesta versão usam o formato 108. Versões anteriores do Tlender e do Tlender Mobile não
abrem esses arquivos: avisam que são de uma versão mais nova. Isso pesa principalmente nas cenas com Grease Pencil ou
grupos de nós, que as versões anteriores não têm. Os arquivos antigos continuam abrindo normalmente nesta versão. Se
você abre os mesmos arquivos numa versão anterior (no PC ou em outro aparelho), guarde uma cópia antes de salvar.

## Grease Pencil: desenhar e animar em 2D {#grease-pencil}
@kind novo
Em **Adicionar > Grease Pencil > Em branco**, na **aba 2D Animation** (ao lado de Animation: **Criar projeto 2D** monta
na cena atual câmera de frente, fundo branco, camadas e materiais) ou com **Animação 2D** na tela de abertura, dá para
desenhar direto na cena.
- **Modo Desenho** com o dedo ou a caneta (a pressão da caneta é lida), estabilizador e suavização, e borracha por
  ponto, por traço ou em caixa.
- A barra de toque ganhou as ferramentas do Grease Pencil: desenhar, apagar, preencher, formas, caixa e interpolar.
  Com dois dedos a vista continua girando sem riscar.
- **Camadas** com opacidade, ocultar e travar, e **onion skin** para ver os quadros vizinhos.
- **Quadros-chave** na Linha do tempo e no Dope Sheet: duplicar, copiar e colar.
- **Balde de preenchimento**, com a opção de fechar vãos.
- **Formas**: retângulo, círculo, linha, polilinha, arco e curva.
- **Modo Edição** por traço: selecionar, mover, girar e escalar, excluir, duplicar e trocar o material.
- **Interpolar** entre duas chaves ou em sequência.
- O desenho aparece no render, por cima da cena.

## Grupos de nós e Pointiness {#nos}
@kind novo
- Arquivos com **grupos de nós** de shader (criados pela IA no Tlender para PC) também abrem no celular. Ainda não há
  editor visual para eles.
- O nó **Geometria** ganhou a saída **Pointiness** (como no Cycles), útil para desgaste nas quinas.
- As ferramentas novas de IA (MCP) desta versão foram feitas e testadas no Tlender para PC.

## Correções {#correcoes}
@kind correcao
- O app podia fechar sozinho ao reconstruir a vista **Renderizada**.
- **Desfazer mais seguro**: um passo que não cabe na memória é descartado com aviso, em vez de fechar o app. O limite
  de memória do desfazer agora conta tudo o que é guardado.
- O relatório de crash passa a dizer quanta memória de vídeo e de desfazer estava em uso.
- Descartar as cópias empacotadas não apaga mais as imagens que só existem dentro do .tlend.
- O manual agora mostra o **negrito** em vez dos asteriscos.
- **Privacidade**: o app não leva mais caminhos de pastas do computador em que foi gerado.

## O que ainda não está pronto {#pendente}
@kind melhoria
- Os nós **AO**, **Bevel** e **Wireframe** ainda não fazem efeito no render.
- Os grupos de nós ainda não têm editor visual.
- O Grease Pencil ainda não foi testado com caneta num aparelho de verdade; avise se algo não responder.
