package io.github.destrukter.fishtank;

import android.Manifest;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelUuid;
import android.text.InputFilter;
import android.view.Gravity;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

/**
 * Remote control for the custom fish tank firmware (see ../src/ble.h and ../src/commands.h).
 * One screen, built in code. All Bluetooth calls run on the main thread through a small queue,
 * because Android only allows one GATT operation at a time.
 */
@SuppressWarnings({"deprecation", "MissingPermission"})
public class MainActivity extends Activity {
    static final UUID SERVICE = UUID.fromString("6f1e0001-3c4b-4e0a-9d2b-5a7f1c2e8b10");
    static final UUID CMD = UUID.fromString("6f1e0002-3c4b-4e0a-9d2b-5a7f1c2e8b10");
    static final UUID STATE = UUID.fromString("6f1e0003-3c4b-4e0a-9d2b-5a7f1c2e8b10");
    static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    static final int BG = 0xFF0B1020, CARD = 0xFF161E38, TEXT = 0xFFE8ECF8, DIM = 0xFF8A93B0,
            ACCENT = 0xFF00DCFF, ACCENT2 = 0xFFFF50C8;
    static final String[] PALETTE = {"00dcff", "ff7814", "ff50c8", "ffd400", "40ff60", "ff3030",
            "3070ff", "a050ff", "ffffff"};
    static final int SIZE_MIN = 24, SIZE_MAX = 100;

    final Handler ui = new Handler(Looper.getMainLooper());
    BluetoothAdapter adapter;
    BluetoothLeScanner scanner;
    BluetoothGatt gatt;
    BluetoothGattCharacteristic cmdChr, stateChr;
    boolean scanning, connected;

    // GATT operation queue
    final ArrayDeque<Runnable> ops = new ArrayDeque<>();
    boolean busy;

    // UI
    TextView status, message;
    Button connectBtn, fishBtn, dogBtn, clockBtn, overlayBtn;
    LinearLayout clockCard;
    EditText clockText;
    final List<Button> styleBtns = new ArrayList<>();
    final List<View> clockSwatches = new ArrayList<>();
    boolean timeSynced, overlayOn;
    SeekBar brightBar, tapBar;
    TextView brightLabel, tapLabel;
    LinearLayout controls, fishCards;
    final List<FishCard> cards = new ArrayList<>();
    boolean applying;              // true while the UI is being filled from the tank's state
    long lastBrightSend;
    String mode = "fish";

    class FishCard {
        int index;
        LinearLayout root;
        TextView title;
        EditText name;
        SeekBar size;
        TextView sizeLabel;
        final List<View> swatches = new ArrayList<>();
        String color = "";
    }

    // ------------------------------------------------------------------ lifecycle

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().setStatusBarColor(BG);
        getWindow().setNavigationBarColor(BG);
        BluetoothManager bm = (BluetoothManager) getSystemService(Context.BLUETOOTH_SERVICE);
        adapter = bm != null ? bm.getAdapter() : null;
        buildUi();
        registerReceiver(bondReceiver, new IntentFilter(BluetoothDevice.ACTION_BOND_STATE_CHANGED));
        setConnected(false, "Not connected");
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        unregisterReceiver(bondReceiver);
        stopScan();
        if (gatt != null) gatt.close();
    }

    // ------------------------------------------------------------------ permissions

    String[] neededPermissions() {
        if (Build.VERSION.SDK_INT >= 31)
            return new String[]{Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT};
        return new String[]{Manifest.permission.ACCESS_FINE_LOCATION};
    }

    boolean hasPermissions() {
        for (String p : neededPermissions())
            if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        if (hasPermissions()) startScan();
        else setStatus("Bluetooth permission is needed to find the tank");
    }

    // ------------------------------------------------------------------ scan and connect

    void onConnectPressed() {
        if (connected || gatt != null || scanning) { disconnect(); return; }
        if (adapter == null) { setStatus("This phone has no Bluetooth"); return; }
        if (!hasPermissions()) { requestPermissions(neededPermissions(), 1); return; }
        if (!adapter.isEnabled()) {
            startActivity(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE));
            return;
        }
        startScan();
    }

    void startScan() {
        scanner = adapter.getBluetoothLeScanner();
        if (scanner == null) { setStatus("Turn Bluetooth on first"); return; }
        ScanFilter filter = new ScanFilter.Builder().setServiceUuid(new ParcelUuid(SERVICE)).build();
        ScanSettings settings = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build();
        scanning = true;
        scanner.startScan(Collections.singletonList(filter), settings, scanCallback);
        setStatus("Looking for the tank…");
        connectBtn.setText("Cancel");
        ui.postDelayed(() -> {
            if (scanning) { stopScan(); setConnected(false, "Tank not found. Is it switched on and close by?"); }
        }, 12000);
    }

    void stopScan() {
        if (scanning && scanner != null) scanner.stopScan(scanCallback);
        scanning = false;
    }

    final ScanCallback scanCallback = new ScanCallback() {
        @Override
        public void onScanResult(int type, ScanResult result) {
            if (!scanning) return;
            stopScan();
            BluetoothDevice dev = result.getDevice();
            setStatus("Connecting…");
            gatt = dev.connectGatt(MainActivity.this, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
        }

        @Override
        public void onScanFailed(int errorCode) {
            scanning = false;
            setConnected(false, "Scan failed (" + errorCode + ")");
        }
    };

    void disconnect() {
        stopScan();
        if (gatt != null) { gatt.disconnect(); gatt.close(); gatt = null; }
        ops.clear();
        busy = false;
        timeSynced = false;
        setConnected(false, "Disconnected");
    }

    final BroadcastReceiver bondReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context c, Intent i) {
            if (gatt == null) return;
            BluetoothDevice d = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
            if (d == null || !d.getAddress().equals(gatt.getDevice().getAddress())) return;
            int state = i.getIntExtra(BluetoothDevice.EXTRA_BOND_STATE, BluetoothDevice.BOND_NONE);
            if (state == BluetoothDevice.BOND_BONDING) setStatus("Pairing… enter the tank's PIN");
            else if (state == BluetoothDevice.BOND_BONDED) { setStatus("Paired"); subscribeAndRead(); }
            else if (state == BluetoothDevice.BOND_NONE) setStatus("Pairing failed. Wrong PIN?");
        }
    };

    final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int st, int newState) {
            ui.post(() -> {
                if (g != gatt) return;
                if (newState == BluetoothProfile.STATE_CONNECTED) {
                    setStatus("Connected, setting up…");
                    if (!g.requestMtu(247)) g.discoverServices();
                } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                    g.close();
                    gatt = null;
                    ops.clear();
                    busy = false;
                    timeSynced = false;
                    setConnected(false, st == 0 ? "Disconnected" : "Connection lost (" + st + ")");
                }
            });
        }

        @Override
        public void onMtuChanged(BluetoothGatt g, int mtu, int st) {
            ui.post(g::discoverServices);
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int st) {
            ui.post(() -> {
                BluetoothGattService svc = g.getService(SERVICE);
                if (svc == null) { setStatus("This device is not a fish tank"); disconnect(); return; }
                cmdChr = svc.getCharacteristic(CMD);
                stateChr = svc.getCharacteristic(STATE);
                if (cmdChr == null || stateChr == null) { setStatus("Unexpected firmware"); disconnect(); return; }
                if (g.getDevice().getBondState() != BluetoothDevice.BOND_BONDED)
                    setStatus("Pairing… enter the tank's PIN when asked");
                subscribeAndRead();
            });
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value, int st) {
            ui.post(() -> onRead(value, st));
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, int st) {
            if (Build.VERSION.SDK_INT >= 33) return;   // the newer callback above handles it
            byte[] v = c.getValue();
            ui.post(() -> onRead(v, st));
        }

        @Override
        public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int st) {
            ui.post(() -> {
                if (st != BluetoothGatt.GATT_SUCCESS) setStatus("Command not accepted (" + st + ")");
                opDone();
            });
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int st) {
            ui.post(MainActivity.this::opDone);
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value) {
            ui.post(MainActivity.this::readState);   // the notification may be cut at the MTU: read all of it
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            if (Build.VERSION.SDK_INT >= 33) return;
            ui.post(MainActivity.this::readState);
        }
    };

    void subscribeAndRead() {
        if (gatt == null || stateChr == null) return;
        enqueue(() -> {
            gatt.setCharacteristicNotification(stateChr, true);
            BluetoothGattDescriptor d = stateChr.getDescriptor(CCCD);
            if (d == null) return false;
            d.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
            return gatt.writeDescriptor(d);
        });
        readState();
    }

    void readState() {
        enqueue(() -> gatt != null && gatt.readCharacteristic(stateChr));
    }

    void onRead(byte[] value, int st) {
        opDone();
        if (st != BluetoothGatt.GATT_SUCCESS) {
            // Encrypted characteristic and no bond yet: Android pairs (asks for the PIN), we read again after.
            if (gatt != null && gatt.getDevice().getBondState() == BluetoothDevice.BOND_NONE) gatt.getDevice().createBond();
            setStatus("Waiting for pairing (" + st + ")");
            return;
        }
        if (value == null) return;
        try {
            applyState(new JSONObject(new String(value, StandardCharsets.UTF_8)));
            setConnected(true, "Connected to " + gatt.getDevice().getName());
            if (!timeSynced) { timeSynced = true; syncTime(); }
        } catch (Exception e) {
            setStatus("Could not read the tank's state");
        }
    }

    // The tank has no battery clock: give it the phone's time and time zone on every connect.
    void syncTime() {
        long now = System.currentTimeMillis();
        int offsetMin = java.util.TimeZone.getDefault().getOffset(now) / 60000;
        send("time " + (now / 1000) + " " + offsetMin);
    }

    void send(String command) {
        if (gatt == null || cmdChr == null || !connected) {
            Toast.makeText(this, "Connect to the tank first", Toast.LENGTH_SHORT).show();
            return;
        }
        byte[] data = command.getBytes(StandardCharsets.UTF_8);
        enqueue(() -> {
            cmdChr.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
            cmdChr.setValue(data);
            return gatt.writeCharacteristic(cmdChr);
        });
    }

    interface Op { boolean run(); }

    void enqueue(Op op) {
        ops.add(() -> { if (!op.run()) opDone(); });
        if (!busy) nextOp();
    }

    void nextOp() {
        Runnable r = ops.poll();
        if (r == null) { busy = false; return; }
        busy = true;
        r.run();
    }

    void opDone() {
        busy = false;
        nextOp();
    }

    // ------------------------------------------------------------------ state -> UI

    void applyState(JSONObject s) throws Exception {
        applying = true;
        try {
            mode = s.optString("mode", "fish");
            styleToggle(fishBtn, mode.equals("fish"));
            styleToggle(dogBtn, mode.equals("dog"));
            styleToggle(clockBtn, mode.equals("clock"));
            fishCards.setVisibility(mode.equals("fish") ? View.VISIBLE : View.GONE);
            clockCard.setVisibility(mode.equals("clock") ? View.VISIBLE : View.GONE);
            overlayBtn.setVisibility(mode.equals("clock") ? View.GONE : View.VISIBLE);
            String cs = s.optString("clock", "digital");
            for (Button b : styleBtns) styleToggle(b, b.getTag().equals(cs));
            if (!clockText.hasFocus()) clockText.setText(s.optString("text", ""));
            String cc = s.optString("ccolor", "");
            for (View sw : clockSwatches) markSwatch(sw, sw.getTag().equals(cc));
            overlayOn = s.optBoolean("overlay", false);
            overlayBtn.setText(overlayOn ? "Time in background: ON" : "Time in background: OFF");
            styleToggle(overlayBtn, overlayOn);
            int b = s.optInt("bright", 80);
            brightBar.setProgress(b);
            brightLabel.setText(b + " %");
            message.setText(s.optString("msg", ""));
            tapBar.setEnabled(s.optBoolean("imu", false));
            JSONArray fish = s.optJSONArray("fish");
            if (fish == null) return;
            while (cards.size() < fish.length()) addFishCard(cards.size());
            for (int i = 0; i < fish.length(); i++) {
                JSONObject f = fish.getJSONObject(i);
                FishCard c = cards.get(i);
                c.title.setText(f.optString("name", "Fish " + (i + 1)));
                if (!c.name.hasFocus()) c.name.setText(f.optString("name", ""));
                int size = f.optInt("size", 50);
                c.size.setProgress(size - SIZE_MIN);
                c.sizeLabel.setText(size + " px");
                c.color = f.optString("color", "");
                for (View sw : c.swatches) markSwatch(sw, sw.getTag().equals(c.color));
            }
        } finally {
            applying = false;
        }
    }

    void setStatus(String s) { status.setText(s); }

    void setConnected(boolean on, String s) {
        connected = on;
        setStatus(s);
        connectBtn.setText(on ? "Disconnect" : gatt != null || scanning ? "Cancel" : "Connect to tank");
        controls.setAlpha(on ? 1f : 0.4f);
    }

    // ------------------------------------------------------------------ UI building

    int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    GradientDrawable rounded(int color, float radius) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radius));
        return g;
    }

    TextView text(String s, float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    Button button(String label, int color, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(16);
        b.setTextColor(0xFF06101E);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setBackground(rounded(color, 14));
        b.setStateListAnimator(null);
        b.setOnClickListener(l);
        return b;
    }

    void styleToggle(Button b, boolean on) {
        b.setBackground(rounded(on ? ACCENT : 0xFF242E50, 14));
        b.setTextColor(on ? 0xFF06101E : TEXT);
    }

    LinearLayout row() {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        return r;
    }

    LinearLayout.LayoutParams weight(float w, int marginDp) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, dp(52), w);
        p.setMargins(dp(marginDp), 0, dp(marginDp), 0);
        return p;
    }

    LinearLayout card(String title) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setBackground(rounded(CARD, 18));
        c.setPadding(dp(16), dp(14), dp(16), dp(16));
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2);
        p.setMargins(0, dp(12), 0, 0);
        c.setLayoutParams(p);
        if (title != null) {
            TextView t = text(title, 13, DIM, true);
            t.setLetterSpacing(0.08f);
            t.setPadding(0, 0, 0, dp(10));
            c.addView(t);
        }
        return c;
    }

    SeekBar seek(int max) {
        SeekBar s = new SeekBar(this);
        s.setMax(max);
        s.setProgressTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        s.setThumbTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        s.setLayoutParams(new LinearLayout.LayoutParams(0, dp(40), 1));
        return s;
    }

    abstract static class SeekDone implements SeekBar.OnSeekBarChangeListener {
        @Override public void onStartTrackingTouch(SeekBar s) {}
    }

    void buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BG);
        scroll.setFillViewport(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(18), dp(28), dp(18), dp(28));
        scroll.addView(root);

        // header
        root.addView(text("Fishtank", 30, TEXT, true));
        status = text("", 14, DIM, false);
        status.setPadding(0, dp(4), 0, dp(12));
        root.addView(status);
        connectBtn = button("Connect to tank", ACCENT, v -> onConnectPressed());
        root.addView(connectBtn, new LinearLayout.LayoutParams(-1, dp(54)));

        controls = new LinearLayout(this);
        controls.setOrientation(LinearLayout.VERTICAL);
        root.addView(controls);

        // what lives in the tank
        LinearLayout tank = card("IN THE TANK");
        LinearLayout modes = row();
        fishBtn = button("🐟 Fish", ACCENT, v -> send("mode fish"));
        dogBtn = button("🐶 Dog", ACCENT, v -> send("mode dog"));
        clockBtn = button("🕒 Clock", ACCENT, v -> send("mode clock"));
        modes.addView(fishBtn, weight(1, 0));
        modes.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        modes.addView(dogBtn, weight(1, 0));
        modes.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        modes.addView(clockBtn, weight(1, 0));
        tank.addView(modes);
        styleToggle(fishBtn, true);
        styleToggle(dogBtn, false);
        styleToggle(clockBtn, false);
        overlayBtn = button("Time in background: OFF", ACCENT, v -> send(overlayOn ? "overlay off" : "overlay on"));
        LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(-1, dp(48));
        op.setMargins(0, dp(10), 0, 0);
        tank.addView(overlayBtn, op);
        styleToggle(overlayBtn, false);
        controls.addView(tank);
        buildClockCard();

        // food and knocks
        LinearLayout food = card("FOOD");
        LinearLayout feedRow = row();
        feedRow.addView(button("Feed", 0xFFFFB050, v -> send("feed 4")), weight(1, 0));
        feedRow.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        feedRow.addView(button("Feed a lot", 0xFFFF8A30, v -> send("feed 10")), weight(1, 0));
        food.addView(feedRow);
        TextView hint = text("Tip: knock twice on the tank to feed, once to startle.", 13, DIM, false);
        hint.setPadding(0, dp(10), 0, 0);
        food.addView(hint);
        controls.addView(food);

        // brightness
        LinearLayout light = card("BRIGHTNESS");
        LinearLayout lr = row();
        brightBar = seek(100);
        brightLabel = text("80 %", 15, TEXT, true);
        brightLabel.setGravity(Gravity.END);
        brightBar.setOnSeekBarChangeListener(new SeekDone() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean user) {
                brightLabel.setText(p + " %");
                long now = System.currentTimeMillis();
                if (user && !applying && now - lastBrightSend > 150) { lastBrightSend = now; send("bright " + p); }
            }
            @Override public void onStopTrackingTouch(SeekBar s) { send("bright " + s.getProgress()); }
        });
        lr.addView(brightBar);
        lr.addView(brightLabel, new LinearLayout.LayoutParams(dp(60), -2));
        light.addView(lr);
        controls.addView(light);

        // one card per fish, created when the state arrives
        fishCards = new LinearLayout(this);
        fishCards.setOrientation(LinearLayout.VERTICAL);
        controls.addView(fishCards);

        // tap sensor
        LinearLayout sensor = card("KNOCK SENSITIVITY");
        LinearLayout tr = row();
        tapBar = seek(90);          // threshold 0.10 .. 1.00 g, left = most sensitive
        tapBar.setProgress(20);
        tapLabel = text("0.30 g", 15, TEXT, true);
        tapLabel.setGravity(Gravity.END);
        tapBar.setOnSeekBarChangeListener(new SeekDone() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean user) {
                tapLabel.setText(String.format(Locale.US, "%.2f g", (p + 10) / 100f));
            }
            @Override public void onStopTrackingTouch(SeekBar s) {
                send(String.format(Locale.US, "tap %.2f", (s.getProgress() + 10) / 100f));
            }
        });
        tr.addView(tapBar);
        tr.addView(tapLabel, new LinearLayout.LayoutParams(dp(70), -2));
        sensor.addView(tr);
        TextView th = text("Left: reacts to light knocks. Right: needs a firm knock.", 13, DIM, false);
        sensor.addView(th);
        LinearLayout sr = row();
        sr.setPadding(0, dp(10), 0, 0);
        sr.addView(button("Test knock", 0xFFB9C3E6, v -> send("tap")), weight(1, 0));
        sensor.addView(sr);
        controls.addView(sensor);

        message = text("", 13, DIM, false);
        message.setPadding(dp(4), dp(14), 0, 0);
        controls.addView(message);

        setContentView(scroll);
    }

    void buildClockCard() {
        clockCard = card("CLOCK STYLE");
        String[][] styles = {{"digital", "Digital"}, {"analog", "Analog"}, {"neon", "Neon"},
                {"matrix", "Dot matrix"}, {"text", "Custom text"}};
        LinearLayout r = null;
        for (int i = 0; i < styles.length; i++) {
            if (i % 3 == 0) {
                r = row();
                r.setPadding(0, i == 0 ? 0 : dp(8), 0, 0);
                clockCard.addView(r);
            }
            String key = styles[i][0];
            Button b = button(styles[i][1], ACCENT, v -> send("clock " + key));
            b.setTag(key);
            b.setTextSize(14);
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, dp(46), 1);
            p.setMargins(i % 3 == 0 ? 0 : dp(4), 0, i % 3 == 2 ? 0 : dp(4), 0);
            r.addView(b, p);
            styleToggle(b, false);
            styleBtns.add(b);
        }
        if (styles.length % 3 != 0) r.addView(new View(this), new LinearLayout.LayoutParams(0, 1, 3 - styles.length % 3));

        TextView tl = text("Custom text (shown instead of the time)", 13, DIM, false);
        tl.setPadding(0, dp(14), 0, dp(6));
        clockCard.addView(tl);
        LinearLayout tr = row();
        clockText = new EditText(this);
        clockText.setSingleLine(true);
        clockText.setTextColor(TEXT);
        clockText.setHintTextColor(DIM);
        clockText.setHint("Your text");
        clockText.setFilters(new InputFilter[]{new InputFilter.LengthFilter(40)});
        clockText.setImeOptions(EditorInfo.IME_ACTION_DONE);
        clockText.setBackground(rounded(0xFF0F1630, 12));
        clockText.setPadding(dp(12), 0, dp(12), 0);
        clockText.setOnEditorActionListener((v, action, ev) -> { showText(); return false; });
        tr.addView(clockText, weight(1, 0));
        tr.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        tr.addView(button("Show", ACCENT2, v -> showText()), new LinearLayout.LayoutParams(dp(90), dp(52)));
        clockCard.addView(tr);

        TextView cl = text("Color", 13, DIM, false);
        cl.setPadding(0, dp(14), 0, dp(6));
        clockCard.addView(cl);
        LinearLayout sw = row();
        for (String hex : PALETTE) {
            View v = new View(this);
            v.setTag(hex);
            markSwatch(v, false);
            v.setOnClickListener(x -> send("clockcolor " + hex));
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, dp(30), 1);
            p.setMargins(dp(3), 0, dp(3), 0);
            sw.addView(v, p);
            clockSwatches.add(v);
        }
        clockCard.addView(sw);
        TextView hint = text("The color is also used for the time in the background.", 13, DIM, false);
        hint.setPadding(0, dp(8), 0, 0);
        clockCard.addView(hint);
        clockCard.setVisibility(View.GONE);
        controls.addView(clockCard);
    }

    void showText() {
        String t = clockText.getText().toString().trim();
        if (t.isEmpty()) return;
        // the tank stores at most 40 bytes of UTF-8 (umlauts take two)
        while (t.getBytes(StandardCharsets.UTF_8).length > 40) t = t.substring(0, t.length() - 1);
        clockText.clearFocus();
        send("text " + t);
        send("clock text");
    }

    void addFishCard(int i) {
        FishCard c = new FishCard();
        c.index = i;
        c.root = card(null);
        c.title = text("Fish " + (i + 1), 20, TEXT, true);
        c.title.setPadding(0, 0, 0, dp(8));
        c.root.addView(c.title);

        LinearLayout nr = row();
        c.name = new EditText(this);
        c.name.setSingleLine(true);
        c.name.setTextColor(TEXT);
        c.name.setHintTextColor(DIM);
        c.name.setHint("Name");
        c.name.setFilters(new InputFilter[]{new InputFilter.LengthFilter(15)});
        c.name.setImeOptions(EditorInfo.IME_ACTION_DONE);
        c.name.setBackground(rounded(0xFF0F1630, 12));
        c.name.setPadding(dp(12), 0, dp(12), 0);
        c.name.setOnEditorActionListener((v, action, ev) -> { rename(c); return false; });
        nr.addView(c.name, weight(1, 0));
        nr.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        Button save = button("Rename", ACCENT2, v -> rename(c));
        nr.addView(save, new LinearLayout.LayoutParams(dp(110), dp(52)));
        c.root.addView(nr);

        LinearLayout sw = row();
        sw.setPadding(0, dp(14), 0, dp(6));
        for (String hex : PALETTE) {
            View v = new View(this);
            v.setTag(hex);
            markSwatch(v, false);
            v.setOnClickListener(x -> send("color " + c.index + " " + hex));
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, dp(30), 1);
            p.setMargins(dp(3), 0, dp(3), 0);
            sw.addView(v, p);
            c.swatches.add(v);
        }
        c.root.addView(sw);

        LinearLayout zr = row();
        zr.addView(text("Size", 15, DIM, false), new LinearLayout.LayoutParams(dp(48), -2));
        c.size = seek(SIZE_MAX - SIZE_MIN);
        c.sizeLabel = text("", 15, TEXT, true);
        c.sizeLabel.setGravity(Gravity.END);
        c.size.setOnSeekBarChangeListener(new SeekDone() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean user) {
                c.sizeLabel.setText((p + SIZE_MIN) + " px");
            }
            @Override public void onStopTrackingTouch(SeekBar s) {
                send("size " + c.index + " " + (s.getProgress() + SIZE_MIN));
            }
        });
        zr.addView(c.size);
        zr.addView(c.sizeLabel, new LinearLayout.LayoutParams(dp(64), -2));
        c.root.addView(zr);

        fishCards.addView(c.root);
        cards.add(c);
    }

    void markSwatch(View v, boolean selected) {
        GradientDrawable g = rounded(Color.parseColor("#" + v.getTag()), 15);
        g.setStroke(dp(selected ? 3 : 1), selected ? Color.WHITE : 0x40FFFFFF);
        v.setBackground(g);
    }

    void rename(FishCard c) {
        String n = c.name.getText().toString().trim();
        if (n.isEmpty()) return;
        c.name.clearFocus();
        send("name " + c.index + " " + n);
    }

    @Override
    public void onBackPressed() {
        if (getCurrentFocus() != null) { getCurrentFocus().clearFocus(); return; }
        super.onBackPressed();
    }
}
