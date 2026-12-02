# Tlender Mobile 0.17
@date 2026-11-20
@summary A interface volta à última salva nas preferências ao abrir e em Arquivo > Novo, como no Blender; Limpar mapa e o IK do personagem desligado por padrão no Retarget.

Estas são as notas da versão 0.17 do Tlender Mobile: a interface salva.

## A interface salva, como no Blender {#interface-salva}
@kind correcao
Mudar abas e áreas não grava mais sozinho nas preferências. A interface fica guardada quando você usa **Salvar
preferências** (Arquivo > Padrões da interface ou o rodapé das Preferências; com mudança não salva ele mostra "*"). Ao
abrir o app e em **Arquivo > Novo** volta a última interface salva.

## Limpar o mapa do Retarget {#retarget-limpar}
@kind novo
**Limpar mapa** em cada lado do Retarget (origem e destino) tira o osso de todos os papéis, para refazer a ligação entre
as armatures do zero (Ctrl+Z desfaz). Na parte Rosto, **Limpar tudo** tira todas as ligações das expressões, com
"Desfazer limpeza" logo ao lado.

## O IK do personagem desligado no Retarget {#retarget-ik}
@kind melhoria
Por padrão o Retarget passa para FK os membros que o rig do personagem tem em IK (mantendo a pose), em qualquer rig: todas
as juntas recebem o movimento e nenhum polo vira o joelho. **Usar o IK do rig** nas opções liga o IK de volta (o movimento
vai pelos controles de IK); um perfil salvo guarda a escolha.
