# Tlender Mobile 0.24
@date 2026-11-22
@summary Texturas, sons e vídeos dentro do .tlend, caminhos relativos (//) para mandar a pasta do projeto, uma procura inteligente quando falta um arquivo, o aviso de "Salvo" ao salvar e arquivos do Blender 2.79.

Estas são as notas da versão 0.24 do Tlender Mobile: as sugestões dos usuários (#159, #160, #165 e #83), as mesmas do Tlender 0.42 do PC.

## Empacotar os arquivos dentro do .tlend {#empacotar}
@kind novo
Arquivo > Dados externos > Empacotar recursos guarda dentro do .tlend uma cópia de cada textura, som, vídeo, volume e fonte
que a cena usa: o arquivo abre em outro computador sem as pastas. Desempacotar recursos tira de volta com as opções do Blender
(na pasta do arquivo, em //textures, //sounds, //videos..., ou no local original, criando ou substituindo, ou só descartar a
cópia). "Empacotar automaticamente" empacota tudo a cada vez que você salva. No Editor de imagem: Imagem > Empacotar.

## Caminhos relativos (//) {#relativos}
@kind novo
Os arquivos que estão dentro da pasta do .tlend agora são gravados como //pasta/arquivo, como no Blender: dá para mover ou
mandar a pasta inteira do projeto e tudo continua achando as texturas. Os que estão fora da pasta continuam com o caminho
completo. Arquivo > Dados externos > Tornar caminhos absolutos volta ao jeito antigo.

## Procura inteligente de arquivos faltando {#procura}
@kind novo
Quando você abre uma cena e uma textura, som ou vídeo não está neste computador, a janela Dados externos abre e procura
sozinha: pelo conteúdo (acha o arquivo mesmo renomeado, pela assinatura que o .tlend grava), pelas pastas do projeto (a pasta
movida para outro disco), pelo nome, por outra extensão (.png que virou .jpg) e por nomes parecidos ("Pele Final" e
"pele_final (2)"). Os encontrados com certeza já vêm marcados; "Usar os encontrados" troca tudo de uma vez (e dá para
desfazer). Também em Arquivo > Dados externos > Procurar arquivos faltando, com "Procurar em outra pasta".

## Aviso de "Salvo" {#salvo}
@kind melhoria
Ao salvar (Ctrl+S ou o botão) aparece embaixo da tela um aviso "Salvo: arquivo.tlend" com um sinal de certo (vermelho, quando não deu para
salvar).

## Arquivos do Blender 2.79 {#blender-279}
@kind novo
Arquivos .blend do Blender 2.79 abrem: as camadas e os grupos viram coleções, os materiais do Blender Internal viram Principled
aproximados (especular, dureza, espelho, vidro, alfa, emissão e texturas) e as luzes chegam com a força certa. Os arquivos dos
Blenders 2.80 a 3.6 foram conferidos com os próprios Blenders; as luzes de área de arquivos anteriores ao 4.0 agora têm a mesma
força que o Blender 4 dá a elas.

## Arquivos salvos nesta versão {#formato}
@kind melhoria
Os .tlend salvos na 0.24 do Mobile (e na 0.42 do PC) não abrem nas versões anteriores do Tlender (o formato ganhou os caminhos relativos e os arquivos
empacotados). Os arquivos antigos continuam abrindo.
