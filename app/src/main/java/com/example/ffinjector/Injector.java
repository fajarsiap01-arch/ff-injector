package com.example.ffinjector;

import android.app.Activity;
import android.os.Bundle;
import android.widget.Button;
import android.widget.TextView;
import java.io.*;

public class Injector extends Activity {
    static { System.loadLibrary("injector"); }
    native void start(int pid);
native void toggle(boolean on);
native void trigger(boolean held);

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        Button btn = new Button(this);
        TextView tv = new TextView(this);
        btn.setText("INJECT");
        btn.setOnClickListener(v -> {
            int pid = findPid();
            if (pid > 0) { start(pid); tv.setText("ok pid=" + pid); }
            else tv.setText("FF not found");
        });
        setContentView(btn);
    }

    int findPid() {
        File[] ps = new File("/proc").listFiles();
        if (ps == null) return -1;
        for (File p : ps) {
            if (!p.getName().matches("\\d+")) continue;
            try {
                BufferedReader br = new BufferedReader(new FileReader(new File(p, "cmdline")));
                String s = br.readLine(); br.close();
                if (s != null && s.contains("com.dts.freefireth"))
                    return Integer.parseInt(p.getName());
            } catch (Exception ignored) {}
        }
        return -1;
    }
}