# Tlender Mobile 0.03
@date 2026-11-04
@summary Relatórios de crash no celular, relatórios de bug salvos, zoom com dois dedos nas janelas e janelas que cabem na tela.

Estas são as notas da versão 0.03 do Tlender Mobile: correções do envio de relatórios e da interface no celular.

## Relatórios de bug no celular {#mobile-report-save}
@kind correcao
Salvar ou enviar um relatório de bug dava "Não foi possível salvar: não foi possível gravar ./bugReport/.../report.md":
a pasta do relatório não era criada no celular. Agora ela é criada e o relatório sai com a data e a hora no nome, como
no PC.

## Relatório quando o app trava {#mobile-crash}
@kind novo
Se o Tlender Mobile travar, ele grava um relatório (o erro, onde no código, as últimas ações e o log) e, ao abrir de
novo, mostra "O Tlender travou na última vez" para enviar aos desenvolvedores, como no PC. Antes o celular não guardava
nada de um crash.

## Zoom nas janelas {#window-zoom}
@kind novo
Juntar ou afastar dois dedos sobre uma janela (Propriedades, Outliner, Linha do tempo, Preferências, a janela do
relatório...) diminui ou aumenta o texto e os botões dela, de 50% a 250%. A viewport 3D e os editores de nodes continuam
com o zoom deles.

## Janelas dentro da tela {#mobile-windows}
@kind correcao
As janelas feitas para a tela do PC (Reportar um bug, Preferências, opções de exportar...) abriam mais largas que o
celular e ficavam cortadas do lado. Agora elas se ajustam à tela.
