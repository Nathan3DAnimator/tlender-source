# Extensão de exemplo / Example extension / Extensión de ejemplo
# Preferências > Extensões > Instalar pasta..., e escolha a pasta extensao_exemplo. Ela chega desligada.
# O que este arquivo põe no programa (menu, painel, eventos) sai quando a extensão é desligada.
import tlender


def T(pt, en, es):
    return {'en_US': en, 'es': es}.get(tlender.ui.language(), pt)


painel = tlender.ui.panel(T('Assentar no chão', 'Drop to the floor', 'Apoyar en el suelo'))


def assentar():
    altura = painel.value('altura')
    movidos = 0
    for i in range(int(tlender.data.scene.object_count)):
        objeto = tlender.data.objects[i]
        if objeto.select:
            x, y, _ = objeto.location
            objeto.location = (x, y, altura)
            movidos += 1
    print(T('objetos movidos:', 'objects moved:', 'objetos movidos:'), movidos)


painel.number('altura', T('Altura (Z)', 'Height (Z)', 'Altura (Z)'), 0.0)
painel.button(T('Assentar', 'Drop', 'Apoyar'), assentar).same_line()
painel.operator('object.duplicate', T('Duplicar', 'Duplicate', 'Duplicar'))
painel.separator()
painel.slider('scene.frame_current', 1, 250, T('Quadro', 'Frame', 'Cuadro'))
tlender.ui.menu_add(T('Assentar no chão', 'Drop to the floor', 'Apoyar en el suelo'), assentar)


def unregister():
    # chamada ao desligar; menus, painéis e eventos desta extensão saem sozinhos
    print(T('extensão desligada', 'extension off', 'extensión desactivada'))
