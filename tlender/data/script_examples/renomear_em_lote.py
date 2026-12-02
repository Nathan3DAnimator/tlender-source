# Renomear em lote / Batch rename / Renombrar en lote
# Renomeia os objetos selecionados: um nome base e, se quiser, um número.
import tlender


def T(pt, en, es):
    return {'en_US': en, 'es': es}.get(tlender.ui.language(), pt)


painel = tlender.ui.panel(T('Renomear em lote', 'Batch rename', 'Renombrar en lote'))


def renomear():
    base = painel.value('base').strip()
    if not base:
        print(T('Escreva um nome base.', 'Type a base name.', 'Escribe un nombre base.'))
        return
    numerar = painel.value('numerar')
    numero = painel.value('inicio')
    feitos = 0
    for i in range(int(tlender.data.scene.object_count)):
        objeto = tlender.data.objects[i]
        if not objeto.select:
            continue
        objeto.name = '%s_%02d' % (base, numero) if numerar else base
        numero += 1
        feitos += 1
    print(T('objetos renomeados:', 'objects renamed:', 'objetos renombrados:'), feitos)


painel.text_field('base', T('Nome base', 'Base name', 'Nombre base'), T('Objeto', 'Object', 'Objeto'))
painel.checkbox('numerar', T('Numerar', 'Number them', 'Numerar'), True)
painel.number('inicio', T('Começar em', 'Start at', 'Empezar en'), 1, 0, 100000)
painel.button(T('Renomear os selecionados', 'Rename the selected', 'Renombrar los seleccionados'), renomear)
print(T('Painel pronto: barra lateral (N), aba Scripts.', 'Panel ready: sidebar (N), Scripts tab.',
        'Panel listo: barra lateral (N), pestaña Scripts.'))
