# Tlender 0.37
@date 2026-11-21
@summary Retarget para todos os auto-rigs e rigs próprios, em IK e FK de mãos e pés, com Configurar rig; rosto modular em shape keys e ossos (painel de sliders); a física dos ossos na malha ao tocar e o bake na timeline; o vídeo do mocap no Image Editor.

Estas são as notas da versão 0.37: o Retarget em qualquer rig e a física dos ossos com a animação.

## Retarget em todos os auto-rigs {#retarget-autorigs}
@kind novo
O Retarget reconhece e mapeia sozinho Auto-Rig Pro, Rigify (o novo, o legado e o FBX), Mixamo, MetaHuman, o Mannequin da Unreal, Character Creator / iClone / AccuRIG, Daz Genesis 8 e 9, VRoid / VRM, HumanIK do Maya e os nomes do Humanoid da Unity. Rigs próprios de estúdio também: membros em pedaços numerados (`Arm1`,
`Arm2`, `Leg1`, `Leg2`), nomes em português e espanhol, e acessórios (chapéu, cabelo, roupa, asas, armas) nunca são
tomados por braço ou perna.

## IK e FK de mãos e pés {#retarget-ikfk}
@kind novo
Mãos e pés vão pelo IK (o controle de IK e o polo) ou pelo FK, cada membro do seu jeito (ex.: pés em IK, mãos em FK).
Rig só com IK, em que a mão é o próprio alvo do IK, vai sempre pelo IK. Uma troca de espaço ("IK Parent") não é mais
tomada por chave IK/FK.

## Configurar rig {#configurar-rig}
@kind novo
Para rig que não é de nenhum auto-rig, a parte **Configurar rig** do Retarget: por membro, o modo (automático, FK ou IK),
os ossos FK, o controle de IK, o polo e a chave IK/FK, e o controle do corpo. "Preencher automático" acha o que der; tudo
vai para o perfil e é aplicado sozinho no próximo personagem do mesmo rig.

## Rosto modular {#rosto-modular}
@kind novo
Expressões próprias além das 52 do ARKit (uma orelha, um focinho, um rosto não humano), em grupos, ligadas a shape keys e
ossos; cada expressão da origem move uma ou várias do personagem, com peso (muitos para muitos). Shape keys em português
(boca, olho, sobrancelha, sorriso...) entram no mapa automático, com a predefinição "Personagens de estúdio (português)".
Quando um driver move a shape key a partir de um slider num painel ao lado da cabeça, o rosto vai pelo slider.

## A física dos ossos com a animação {#fisica-ossos}
@kind correcao
A física dos ossos chegava à malha só depois do bake (os ossos de deformação que copiam um controle com física ficavam
na pose animada). Agora segue ao tocar. Em Modo Pose com a timeline parada o osso com física mostra a sua animação, para
posar e animar; tocando, a física segue essas keys. **Bake para keys** grava na ação da timeline (uma key por quadro),
com o Desfazer bake; "Camada nova" continua.

## Vídeos e o mocap no Image Editor {#videos}
@kind melhoria
Vídeos e sequências de imagens só são decodificados com o play quando estão à vista (um Image Editor ou uma vista com
textura): sem o lag de antes. Na aba Mocap, **Ver o vídeo no Image Editor** mostra o vídeo seguindo a timeline, para
comparar no polimento.
