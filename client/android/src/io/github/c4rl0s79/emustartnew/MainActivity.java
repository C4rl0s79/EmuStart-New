package io.github.c4rl0s79.emustartnew;

import android.content.Context;
import android.content.Intent;
import android.hardware.input.InputManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;

import androidx.core.content.FileProvider;

import org.qtproject.qt.android.bindings.QtActivity;

import java.io.File;
import java.util.ArrayList;

// Okno programu. Zdarzenia pada idą do `GamepadInput` (C++), reszta zwykłą drogą Qt.
public class MainActivity extends QtActivity implements InputManager.InputDeviceListener {
    private static MainActivity current;
    private static boolean connected; // metody natywne zarejestrowane; wcześniejsze wywołanie to awaria programu

    private static native void button(int code, boolean down, int vendor);

    private static native void axes(float[] values, int vendor);

    private static native void devices(String[] ids, String[] names);

    // Z wątku Qt, gdy C++ jest gotowe.
    static void connect() {
        final MainActivity activity = current;
        if (activity == null) {
            return;
        }
        activity.runOnUiThread(() -> {
            connected = true;
            activity.publish();
        });
    }

    @Override
    public void onCreate(Bundle state) {
        current = this;
        getIntent().replaceExtras((Bundle) null); // program nie przyjmuje parametrów z zewnątrz
        super.onCreate(state);
        input().registerInputDeviceListener(this, null);
    }

    @Override
    public void onPause() {
        super.onPause();
        Emulators.left();
    }

    @Override
    public void onResume() {
        super.onResume();
        Emulators.back();
    }

    @Override
    protected void onDestroy() {
        Emulators.closing();
        input().unregisterInputDeviceListener(this);
        super.onDestroy();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        final int code = e.getKeyCode();
        // „Wstecz”, menu i głośność z pada idą zwykłą drogą.
        final boolean pad = !e.isSystem() && (e.isFromSource(InputDevice.SOURCE_GAMEPAD)
                || KeyEvent.isGamepadButton(code) || isPad(e.getDevice()));
        if (!connected || !pad) {
            return super.dispatchKeyEvent(e);
        }
        // Spust zgłaszany i jako przycisk, i jako oś to jedno naciśnięcie: liczy się oś.
        final boolean trigger = code == KeyEvent.KEYCODE_BUTTON_L2 || code == KeyEvent.KEYCODE_BUTTON_R2;
        if (e.getRepeatCount() == 0 && !(trigger && hasTriggerAxis(e.getDevice()))) {
            button(code, e.getAction() == KeyEvent.ACTION_DOWN, vendor(e.getDevice()));
        }
        return true;
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (!connected || !e.isFromSource(InputDevice.SOURCE_JOYSTICK) || e.getAction() != MotionEvent.ACTION_MOVE) {
            return super.dispatchGenericMotionEvent(e);
        }
        axes(new float[] {
                e.getAxisValue(MotionEvent.AXIS_X), e.getAxisValue(MotionEvent.AXIS_Y),
                e.getAxisValue(MotionEvent.AXIS_RZ),
                e.getAxisValue(MotionEvent.AXIS_HAT_X), e.getAxisValue(MotionEvent.AXIS_HAT_Y),
                Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE)),
                Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS))},
            vendor(e.getDevice()));
        return true;
    }

    @Override
    public void onInputDeviceAdded(int id) {
        publish();
    }

    @Override
    public void onInputDeviceRemoved(int id) {
        publish();
    }

    @Override
    public void onInputDeviceChanged(int id) {
        publish();
    }

    private InputManager input() {
        return (InputManager) getSystemService(Context.INPUT_SERVICE);
    }

    private void publish() {
        if (!connected) {
            return;
        }
        final ArrayList<String> ids = new ArrayList<>();
        final ArrayList<String> names = new ArrayList<>();
        for (int id : InputDevice.getDeviceIds()) {
            final InputDevice d = InputDevice.getDevice(id);
            if (isPad(d)) {
                ids.add(d.getDescriptor());
                names.add(d.getName());
            }
        }
        devices(ids.toArray(new String[0]), names.toArray(new String[0]));
    }

    // Czytnik linii papilarnych i przyciski obudowy też bywają „padem”; prawdziwy ma przycisk A.
    private static boolean isPad(InputDevice d) {
        return d != null && !d.isVirtual() && d.supportsSource(InputDevice.SOURCE_GAMEPAD)
                && d.hasKeys(KeyEvent.KEYCODE_BUTTON_A)[0];
    }

    private static boolean hasTriggerAxis(InputDevice d) {
        return d != null && (d.getMotionRange(MotionEvent.AXIS_LTRIGGER) != null
                || d.getMotionRange(MotionEvent.AXIS_BRAKE) != null);
    }

    private static int vendor(InputDevice d) {
        return d == null ? 0 : d.getVendorId();
    }

    public static boolean installApk(Context context, String path) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && !context.getPackageManager().canRequestPackageInstalls()) {
            Intent allow = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + context.getPackageName()));
            allow.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            context.startActivity(allow);
            return false;
        }
        Uri uri = FileProvider.getUriForFile(context, context.getPackageName() + ".games", new File(path));
        Intent intent = new Intent(Intent.ACTION_VIEW);
        intent.setDataAndType(uri, "application/vnd.android.package-archive");
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        context.startActivity(intent);
        return true;
    }
}
