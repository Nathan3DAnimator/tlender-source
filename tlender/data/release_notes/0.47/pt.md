# Tlender 0.47
@date 2026-11-24
@summary O código do Tlender agora é aberto (GPL v3) e o editor de episódios começa sem pasta escolhida.

Estas são as notas da versão 0.47.

## Código aberto {#codigo-aberto}
@kind novo
O código do Tlender agora é público, em github.com/Nathan3DAnimator/tlender-source, sob a licença GPL-3.0-or-later (a
mesma família do Blender), com uma permissão a mais para o NVIDIA DLSS, o DirectML e o ARCore. Quem quiser pode ler,
compilar e estudar o programa. O SDK do DLSS não pode ir junto (a licença da NVIDIA não permite), então um script baixa
os arquivos direto do repositório da NVIDIA na hora de compilar. Uma cópia compilada do código público não manda
relatórios nem dados de uso; as atualizações continuam vindo só das releases oficiais, assinadas pelo autor.

## Editor de episódios sem pasta escolhida {#episodios}
@kind correcao
O editor de episódios abria apontando para uma pasta que só existia no computador do autor, e mostrava "a pasta da série
não foi encontrada". Agora ele começa sem pasta: escolha a pasta da série uma vez e ela fica lembrada nas configurações
do programa.

