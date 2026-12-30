package io.github.c4rl0s79.emustartnew;

import android.app.Service;
import android.content.Intent;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ParcelFileDescriptor;
import android.os.Process;
import android.os.RemoteException;

// Jeden obraz z internetu w osobnym procesie bez uprawnień (`isolatedProcess`: bez sieci, bez plików aplikacji).
// Dostaje tylko dwa potoki; po jednym obrazie proces się kończy, więc zły obraz nie dosięgnie następnego.
public final class DecodeService extends Service {
    static final int DECODE = IBinder.FIRST_CALL_TRANSACTION;

    static native void decode(int input, int output, String[] args);

    @Override
    public IBinder onBind(Intent intent) {
        return new Binder() {
            @Override
            protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
                if (code != DECODE) {
                    return super.onTransact(code, data, reply, flags);
                }
                ParcelFileDescriptor input = data.readFileDescriptor();
                ParcelFileDescriptor output = data.readFileDescriptor();
                String[] args = data.createStringArray();
                long timeout = data.readLong();
                start(() -> {
                    try {
                        Thread.sleep(timeout);
                    } catch (InterruptedException e) {
                        // koniec procesu i tak następuje niżej
                    }
                    Process.killProcess(Process.myPid());
                }, "limit czasu");
                start(() -> {
                    try {
                        System.loadLibrary("es-imgdec");
                        decode(input.detachFd(), output.detachFd(), args);
                    } finally {
                        Process.killProcess(Process.myPid());
                    }
                }, "obraz");
                return true;
            }
        };
    }

    private static void start(Runnable work, String name) {
        new Thread(work, name).start();
    }
}
