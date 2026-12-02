# Relatório da cena / Scene report / Informe de la escena
# Conta os objetos por tipo e lista os escondidos. Escreve no Console Python e fica no menu Scripts.
import tlender


def T(pt, en, es):
    return {'en_US': en, 'es': es}.get(tlender.ui.language(), pt)


def relatorio():
    tipos, escondidos = {}, []
    cena = tlender.data.scene
    for i in range(int(cena.object_count)):
        objeto = tlender.data.objects[i]
        tipos[objeto.type] = tipos.get(objeto.type, 0) + 1
        if objeto.hide:
            escondidos.append(objeto.name)
    print(T('Objetos:', 'Objects:', 'Objetos:'), int(cena.object_count))
    for tipo in sorted(tipos):
        print('  %s: %d' % (tipo, tipos[tipo]))
    print(T('Quadros:', 'Frames:', 'Cuadros:'), int(cena.frame_start), '-', int(cena.frame_end), '@', cena.fps)
    if escondidos:
        print(T('Escondidos:', 'Hidden:', 'Ocultos:'), ', '.join(escondidos))


tlender.ui.menu_add(T('Relatório da cena', 'Scene report', 'Informe de la escena'), relatorio)
relatorio()
