package org.mkwrecomp.app;

import android.os.Bundle;
import android.view.WindowManager;
import java.io.File;
import org.libsdl.app.SDLActivity;

/** The recomp's window. A library the build tools put in the app's private files wins over the packaged one. */
public class GameActivity extends SDLActivity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        getExternalFilesDir(null);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setSustainedPerformanceMode(false);
    }

    @Override protected String[] getLibraries() { return new String[] {"SDL3", "main"}; }

    private File own(String lib) { return new File(getFilesDir(), "lib" + lib + ".so"); }

    @Override public void loadLibraries() {
        System.loadLibrary("SDL3");
        if (own("main").exists()) System.load(own("main").getPath());
        else System.loadLibrary("main");
    }

    @Override protected String getMainSharedObject() {
        return own("main").exists() ? own("main").getPath() : "libmain.so";
    }
}
