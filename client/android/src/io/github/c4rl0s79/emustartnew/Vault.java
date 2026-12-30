package io.github.c4rl0s79.emustartnew;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import java.util.Arrays;
import javax.crypto.AEADBadTagException;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

// Szyfruje sekrety kluczem z Android Keystore: AES-256-GCM, 12 bajtów IV i szyfrogram.
// Klucza nie da się wyjąć z urządzenia; null = dane zmienione albo z innego urządzenia; chwilowa odmowa
// systemu przy odczycie to wyjątek, żeby nikt nie wziął jej za uszkodzone dane.
final class Vault {
    private static final String STORE = "AndroidKeyStore";
    private static final String ALIAS = "emustart-secrets";
    private static final String CIPHER = "AES/GCM/NoPadding";
    private static final int IV = 12;

    private Vault() {}

    static synchronized byte[] seal(byte[] clear, byte[] context) {
        try {
            KeyStore store = store();
            // Nowy klucz pod istniejącą nazwą zniszczyłby wszystko, co zaszyfrował poprzedni.
            SecretKey key = store.containsAlias(ALIAS) ? key(store) : create();
            Cipher cipher = Cipher.getInstance(CIPHER);
            cipher.init(Cipher.ENCRYPT_MODE, key);
            cipher.updateAAD(context);
            byte[] iv = cipher.getIV();
            byte[] body = cipher.doFinal(clear);
            if (iv.length != IV) {
                return null;
            }
            byte[] out = Arrays.copyOf(iv, IV + body.length);
            System.arraycopy(body, 0, out, IV, body.length);
            return out;
        } catch (GeneralSecurityException | java.io.IOException | RuntimeException e) {
            return null;
        } finally {
            Arrays.fill(clear, (byte) 0);
        }
    }

    static synchronized byte[] open(byte[] sealed, byte[] context)
            throws GeneralSecurityException, java.io.IOException {
        KeyStore store = store();
        if (sealed.length <= IV || !store.containsAlias(ALIAS)) {
            return null;
        }
        SecretKey key = key(store);
        try {
            Cipher cipher = Cipher.getInstance(CIPHER);
            cipher.init(Cipher.DECRYPT_MODE, key, new GCMParameterSpec(128, sealed, 0, IV));
            cipher.updateAAD(context);
            return cipher.doFinal(sealed, IV, sealed.length - IV);
        } catch (AEADBadTagException e) {
            return null;
        }
    }

    private static KeyStore store() throws GeneralSecurityException, java.io.IOException {
        KeyStore store = KeyStore.getInstance(STORE);
        store.load(null);
        return store;
    }

    private static SecretKey key(KeyStore store) throws GeneralSecurityException {
        SecretKey key = (SecretKey) store.getKey(ALIAS, null);
        if (key == null) {
            throw new GeneralSecurityException("klucz chwilowo niedostępny");
        }
        return key;
    }

    private static SecretKey create() throws GeneralSecurityException {
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, STORE);
        generator.init(new KeyGenParameterSpec.Builder(
                ALIAS, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .build());
        return generator.generateKey();
    }
}
