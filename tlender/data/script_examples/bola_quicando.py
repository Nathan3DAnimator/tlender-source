# Bola quicando / Bouncing ball / Pelota que rebota
# Cria uma esfera com um ciclo de quique que se repete. Aperte Espaço para tocar.
import tlender


def T(pt, en, es):
    return {'en_US': en, 'es': es}.get(tlender.ui.language(), pt)


painel = tlender.ui.panel(T('Bola quicando', 'Bouncing ball', 'Pelota que rebota'))


def criar():
    altura = painel.value('altura')
    metade = painel.value('metade')
    nome = tlender.ops.object.add(type='sphere', name=T('Bola', 'Ball', 'Pelota'))
    bola = tlender.data.objects[nome]
    # no alto, no chão, no alto (o raio da esfera nova é 1)
    for quadro, z in ((1, 1.0 + altura), (1 + metade, 1.0), (1 + 2 * metade, 1.0 + altura)):
        bola.location = (0.0, 0.0, z)
        tlender.ops.anim.keyframe_insert(channels='location', frame=quadro)
    tlender.ops.anim.extrapolation(mode='cycle')
    tlender.ops.scene.frame_set(frame=1)
    print(T('ciclo de', 'cycle of', 'ciclo de'), 2 * metade, T('quadros em', 'frames on', 'cuadros en'), nome)


painel.number('altura', T('Altura', 'Height', 'Altura'), 3.0, 0.1, 100.0)
painel.number('metade', T('Quadros da queda', 'Frames to fall', 'Cuadros de la caída'), 12, 2, 1000)
painel.button(T('Criar a bola', 'Make the ball', 'Crear la pelota'), criar)
print(T('Painel pronto: barra lateral (N), aba Scripts.', 'Panel ready: sidebar (N), Scripts tab.',
        'Panel listo: barra lateral (N), pestaña Scripts.'))
