# Tlender Mobile 0.17
@date 2026-11-20
@summary The interface goes back to the one last saved in the preferences when the app opens and on File > New, as in Blender; Clear Map and the character's IK off by default in the Retarget.

These are the release notes of Tlender Mobile version 0.17: the saved interface.

## The saved interface, as in Blender {#interface-salva}
@kind correcao
Changing tabs and areas no longer writes the preferences by itself. The interface is kept when you use **Save
Preferences** (File > Defaults or the Preferences' footer; with an unsaved change it shows "*"). When the app opens and on
**File > New** the interface last saved comes back.

## Clearing the Retarget map {#retarget-limpar}
@kind novo
**Clear Map** on each side of the Retarget (source and target) takes the bone off every role, to link the armatures
again from scratch (Ctrl+Z undoes it). On the Face part, **Clear All** removes every expression's link, with "Undo
Clear" right beside it.

## The character's IK off in the Retarget {#retarget-ik}
@kind melhoria
By default the Retarget switches to FK the limbs the character's rig has in IK (keeping the pose), on any rig: every joint
takes the motion and no pole flips the knee. **Use the Rig's IK** in the options turns the IK back on (the motion goes
through the IK controls); a saved profile keeps the choice.
