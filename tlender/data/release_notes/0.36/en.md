# Tlender 0.36
@date 2026-11-20
@summary Fix: 0.35 closed on start when the saved interface had a Retarget editor; and the safe start, which opens with the factory tabs after a start that closed.

These are the release notes of version 0.36: a fix of 0.35.

## 0.35 closed on start {#retarget-crash}
@kind correcao
With a Retarget editor in the saved interface and no armature on one of its sides, Tlender closed right on start (the
Clear Map button). Fixed. **If 0.35 closes on start on your PC**, it cannot update by itself: download
`Tlender-0.36-win64.zip` on this page and extract it over the Tlender folder.

## Safe start {#abertura-segura}
@kind melhoria
If a start closes in its first seconds, the next one opens with the factory tabs (your interface stays saved in the
preferences) and checks for an update at once, so the fix can come.
