# Distribuir os selecionados / Spread the selected / Distribuir los seleccionados
# Põe os objetos selecionados em linha, em grade ou em círculo, em volta da origem.
import math

import tlender


def T(pt, en, es):
    return {'en_US': en, 'es': es}.get(tlender.ui.language(), pt)


FORMAS = [T('Linha', 'Line', 'Línea'), T('Grade', 'Grid', 'Rejilla'), T('Círculo', 'Circle', 'Círculo')]
painel = tlender.ui.panel(T('Distribuir', 'Spread', 'Distribuir'))


def distribuir():
    forma = FORMAS.index(painel.value('forma'))
    passo = painel.value('passo')
    quais = [i for i in range(int(tlender.data.scene.object_count)) if tlender.data.objects[i].select]
    n = len(quais)
    colunas = max(1, math.ceil(math.sqrt(n)))
    for k, i in enumerate(quais):
        objeto = tlender.data.objects[i]
        z = objeto.location[2]
        if forma == 0:
            x, y = (k - (n - 1) / 2) * passo, 0.0
        elif forma == 1:
            x, y = (k % colunas) * passo, (k // colunas) * passo
        else:
            # a distância entre vizinhos no círculo é o passo
            raio = passo / (2 * math.sin(math.pi / n)) if n > 1 else 0.0
            angulo = 2 * math.pi * k / n
            x, y = raio * math.cos(angulo), raio * math.sin(angulo)
        objeto.location = (x, y, z)
    print(T('objetos distribuidos:', 'objects spread:', 'objetos distribuidos:'), n)


painel.choice('forma', T('Forma', 'Shape', 'Forma'), FORMAS)
painel.number('passo', T('Distância', 'Distance', 'Distancia'), 3.0, 0.0, 1000.0)
painel.button(T('Distribuir os selecionados', 'Spread the selected', 'Distribuir los seleccionados'), distribuir)
print(T('Painel pronto: barra lateral (N), aba Scripts.', 'Panel ready: sidebar (N), Scripts tab.',
        'Panel listo: barra lateral (N), pestaña Scripts.'))
