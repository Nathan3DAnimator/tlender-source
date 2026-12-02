# Escada por medidas / Stairs from measures / Escalera a medida
# Cria um painel na aba Scripts da barra lateral (N): escolha os degraus e aperte o botão.
import tlender


def T(pt, en, es):
    return {'en_US': en, 'es': es}.get(tlender.ui.language(), pt)


painel = tlender.ui.panel(T('Escada', 'Stairs', 'Escalera'))


def criar():
    degraus = painel.value('degraus')
    largura = painel.value('largura')
    piso = painel.value('piso')
    espelho = painel.value('espelho')
    nomes = []
    for i in range(degraus):
        altura = espelho * (i + 1)
        nome = tlender.ops.object.add(type='cube', name=T('Degrau', 'Step', 'Peldaño'))
        degrau = tlender.data.objects[nome]
        # o cubo novo mede 2: a escala é a metade da medida
        degrau.scale = (largura / 2, piso / 2, altura / 2)
        degrau.location = (0.0, piso * i, altura / 2)
        nomes.append(nome)
    tlender.ops.object.select_all(action='deselect')
    for nome in nomes:
        tlender.ops.object.select(name=nome, extend=True)
    print(T('degraus criados:', 'steps made:', 'peldaños creados:'), len(nomes))


painel.number('degraus', T('Degraus', 'Steps', 'Peldaños'), 8, 1, 100)
painel.number('largura', T('Largura', 'Width', 'Ancho'), 2.0, 0.1, 100.0)
painel.number('piso', T('Piso', 'Tread', 'Huella'), 0.3, 0.05, 10.0)
painel.number('espelho', T('Espelho', 'Rise', 'Contrahuella'), 0.18, 0.02, 10.0)
painel.button(T('Criar escada', 'Make stairs', 'Crear escalera'), criar)
print(T('Painel pronto: barra lateral (N), aba Scripts.', 'Panel ready: sidebar (N), Scripts tab.',
        'Panel listo: barra lateral (N), pestaña Scripts.'))
