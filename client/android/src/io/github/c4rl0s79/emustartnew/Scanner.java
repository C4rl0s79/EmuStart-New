package io.github.c4rl0s79.emustartnew;

import android.app.Activity;
import com.google.mlkit.vision.barcode.common.Barcode;
import com.google.mlkit.vision.codescanner.GmsBarcodeScannerOptions;
import com.google.mlkit.vision.codescanner.GmsBarcodeScanning;

// Kod QR ze strony serwera. Aparat obsługuje Google Play, więc aplikacja nie ma do niego dostępu.
final class Scanner {
    private Scanner() {}

    // `text` puste i `failed` = false: rezygnacja.
    static native void done(String text, boolean failed);

    static void scan(Activity activity) {
        activity.runOnUiThread(() -> {
            try {
                GmsBarcodeScannerOptions options =
                    new GmsBarcodeScannerOptions.Builder().setBarcodeFormats(Barcode.FORMAT_QR_CODE).build();
                GmsBarcodeScanning.getClient(activity, options).startScan()
                    .addOnSuccessListener(code -> {
                        String text = code.getRawValue();
                        done(text == null ? "" : text, text == null);
                    })
                    .addOnCanceledListener(() -> done("", false))
                    .addOnFailureListener(e -> done("", true));
            } catch (RuntimeException e) {
                done("", true);
            }
        });
    }
}
