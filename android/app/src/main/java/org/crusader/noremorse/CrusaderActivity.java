package org.crusader.noremorse;

import android.content.res.AssetManager;
import android.os.Bundle;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

public class CrusaderActivity extends SDLActivity {

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "SDL2",
            "main"
        };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        prepareStorage();
        super.onCreate(savedInstanceState);
    }

    @Override
    protected String[] getArguments() {
        File baseDir = getExternalFilesDir(null);
        File dataDir = new File(baseDir, "data");
        return new String[] { dataDir.getAbsolutePath() };
    }

    private void prepareStorage() {
        File baseDir = getExternalFilesDir(null);
        if (baseDir == null) return;

        File dataDir = new File(baseDir, "data");
        if (!dataDir.exists()) {
            dataDir.mkdirs();
        }

        try {
            copyAssetDir(getAssets(), "runtime", baseDir);
        } catch (IOException e) {
            e.printStackTrace();
        }
    }

    private void copyAssetDir(AssetManager am, String assetPath, File outDir) throws IOException {
        String[] entries = am.list(assetPath);
        if (entries == null || entries.length == 0) {
            // Single file
            if (!outDir.exists()) {
                File parent = outDir.getParentFile();
                if (parent != null && !parent.exists()) parent.mkdirs();
                try (InputStream in = am.open(assetPath);
                     OutputStream out = new FileOutputStream(outDir)) {
                    byte[] buf = new byte[16384];
                    int len;
                    while ((len = in.read(buf)) > 0) {
                        out.write(buf, 0, len);
                    }
                }
            }
            return;
        }
        if (!outDir.exists()) outDir.mkdirs();
        for (String entry : entries) {
            copyAssetDir(am, assetPath + "/" + entry, new File(outDir, entry));
        }
    }
}
