package com.tlender.mobile;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Process;

// Starts the Tlender again in a new process (relatório #170, the idea of the ProcessPhoenix library). The app's native
// side keeps global state made to run once per process: when Android destroys the activity and makes a new one in the
// same process (right after an update, or a configuration change the app does not take itself), a second native main
// started next to the first one and crashed in renderer_init on the first one's Vulkan objects. The new activity sends
// here instead (TlenderActivity.onCreate); this activity runs in its own process (":restart" in the manifest), ends the
// app's process and opens the app again, clean.
public class RestartActivity extends Activity {
    static final String EXTRA_PID = "tlender_restart_pid";
    static final String EXTRA_INTENT = "tlender_restart_intent";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        Intent it = getIntent();
        int pid = it.getIntExtra(EXTRA_PID, -1);
        if (pid > 0 && pid != Process.myPid()) Process.killProcess(pid); // the old app process (its native main too)
        Intent again = it.getParcelableExtra(EXTRA_INTENT);
        if (again == null) again = new Intent(this, TlenderActivity.class);
        again.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        startActivity(again);
        finish();
        Runtime.getRuntime().exit(0); // this small process goes too
    }
}
