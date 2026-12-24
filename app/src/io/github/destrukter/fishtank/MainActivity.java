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
    static final UUID GAME = UUID.fromString("6f1e0004-3c4b-4e0a-9d2b-5a7f1c2e8b10");
    static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    static final int BG = 0xFF0B1020, CARD = 0xFF161E38, TEXT = 0xFFE8ECF8, DIM = 0xFF8A93B0,
            ACCENT = 0xFF00DCFF, ACCENT2 = 0xFFFF50C8;
    static final String[] PALETTE = {"00dcff", "ff7814", "ff50c8", "ffd400", "40ff60", "ff3030",
            "3070ff", "a050ff", "ffffff"};
    // The store: same species as the firmware (src/aquarium.cpp). {key, name, price, start value, per day}
    static final Object[][] SPECIES = {
            {"starter", "Starter fish", 0, 0, 1},
            {"clown", "Clownfish", 15, 5, 2},
            {"angel", "Angelfish", 40, 15, 3},
            {"betta", "Betta", 80, 30, 5},
            {"koi", "Golden koi", 150, 60, 8},
    };
    static final int MAX_FISH = 3;

    final Handler ui = new Handler(Looper.getMainLooper());
    BluetoothAdapter adapter;
    BluetoothLeScanner scanner;
    BluetoothGatt gatt;
    BluetoothGattCharacteristic cmdChr, stateChr, gameChr;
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
    LinearLayout controls, fishCards, gameCard, storeCard, dogCard, foodCard;
    final List<FishCard> cards = new ArrayList<>();
    TextView coinsLabel, gameInfo, knockHint, timerLabel, storeInfo;
    Button piranhaAllBtn, starterBtn, feedBtn, feedLotBtn, timerBtn;
    final List<Button> buyBtns = new ArrayList<>();
    int coins, fishCount;
    boolean hasStarter, cacheRefreshed;
    TextView noFish, fishHeader, knockStatus;

    // knock calibration: the tank records, the app tells you what to do
    static final String[] CAL_STEPS = {"still", "top", "double", "side"};
    static final int[] CAL_TARGET = {0, 6, 5, 8};
    static final String[] CAL_TITLE = {"Keep the tank still", "Knock ONCE on top", "Knock TWICE on top",
            "Knock once on a SIDE"};
    static final String[] CAL_HELP = {
            "Put the tank down and don't touch it. This measures how much it wobbles on its own.",
            "One knock, the way you would to feed the fish. Wait for the counter to go up, then knock again.",
            "Two quick knocks, like a double click. Wait about a second between the pairs.",
            "One knock on a side. Use all four sides: left, right, front and back, two each."};
    LinearLayout calPanel;
    TextView calTitle, calHelp, calCounter, calResult;
    Button calNext, calRedo, calStartBtn;
    int calIndex = -1;           // step shown, -1 = not calibrating
    boolean calWaitingResult;
    boolean applying;              // true while the UI is being filled from the tank's state
    long lastBrightSend;
    String mode = "fish";

    class FishCard {
        int index;
        LinearLayout root, swatchRow;
        TextView title, info;
        View hungerFill, hungerRest;
        EditText name;
        Button piranhaBtn, removeBtn;
        final List<View> swatches = new ArrayList<>();
        String color = "", nameNow = "", state = "ok";
        int value;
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
            cacheRefreshed = false;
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
                gameChr = svc.getCharacteristic(GAME);
                if (gameChr == null && !cacheRefreshed) {
                    // Android remembers a paired device's services: after a firmware update it may not
                    // know the game characteristic yet. Forget the cached list and look again.
                    cacheRefreshed = true;
                    refreshCache(g);
                    ui.postDelayed(g::discoverServices, 600);
                    return;
                }
                if (gameChr == null) setStatus("The tank's firmware has no game yet: please update it");
                if (cmdChr == null || stateChr == null) { setStatus("Unexpected firmware"); disconnect(); return; }
                if (g.getDevice().getBondState() != BluetoothDevice.BOND_BONDED)
                    setStatus("Pairing… enter the tank's PIN when asked");
                subscribeAndRead();
            });
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value, int st) {
            ui.post(() -> onRead(c.getUuid(), value, st));
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, int st) {
            if (Build.VERSION.SDK_INT >= 33) return;   // the newer callback above handles it
            byte[] v = c.getValue();
            ui.post(() -> onRead(c.getUuid(), v, st));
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
            ui.post(() -> read(c));   // the notification may be cut at the MTU: read all of it
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            if (Build.VERSION.SDK_INT >= 33) return;
            ui.post(() -> read(c));
        }
    };

    static void refreshCache(BluetoothGatt g) {
        try {
            g.getClass().getMethod("refresh").invoke(g);   // hidden API, present on all Android versions
        } catch (Exception ignored) {
        }
    }

    void subscribeAndRead() {
        if (gatt == null || stateChr == null) return;
        subscribe(stateChr);
        if (gameChr != null) subscribe(gameChr);
        read(stateChr);
        if (gameChr != null) read(gameChr);
    }

    void subscribe(BluetoothGattCharacteristic c) {
        enqueue(() -> {
            gatt.setCharacteristicNotification(c, true);
            BluetoothGattDescriptor d = c.getDescriptor(CCCD);
            if (d == null) return false;
            d.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
            return gatt.writeDescriptor(d);
        });
    }

    void read(BluetoothGattCharacteristic c) {
        if (c == null) return;
        BluetoothGattCharacteristic own = c.getUuid().equals(GAME) ? gameChr : stateChr;   // ours, not a copy
        enqueue(() -> gatt != null && own != null && gatt.readCharacteristic(own));
    }

    void onRead(UUID which, byte[] value, int st) {
        opDone();
        if (st != BluetoothGatt.GATT_SUCCESS) {
            // Encrypted characteristic and no bond yet: Android pairs (asks for the PIN), we read again after.
            if (gatt != null && gatt.getDevice().getBondState() == BluetoothDevice.BOND_NONE) gatt.getDevice().createBond();
            setStatus("Waiting for pairing (" + st + ")");
            return;
        }
        if (value == null) return;
        try {
            JSONObject json = new JSONObject(new String(value, StandardCharsets.UTF_8));
            if (GAME.equals(which)) { applyGame(json); return; }
            applyState(json);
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
            boolean fishMode = mode.equals("fish"), dogMode = mode.equals("dog");
            gameCard.setVisibility(fishMode ? View.VISIBLE : View.GONE);
            fishCards.setVisibility(fishMode ? View.VISIBLE : View.GONE);
            storeCard.setVisibility(fishMode ? View.VISIBLE : View.GONE);
            dogCard.setVisibility(dogMode ? View.VISIBLE : View.GONE);
            foodCard.setVisibility(fishMode || dogMode ? View.VISIBLE : View.GONE);
            feedBtn.setText(dogMode ? "🍗 Chicken wing" : "Feed");
            feedLotBtn.setText(dogMode ? "3 wings" : "Feed a lot");
            knockHint.setText(fishMode ? "Knock on top: feed  ·  on a side: trim the plants\nTwice on top: next mode"
                    : dogMode ? "Knock on top: chicken wing  ·  on a side: throw the ball\nTwice on top: next mode"
                    : "Knock on top: next style  ·  on a side: start / stop the timer\nTwice on top: next mode");
            String timer = s.optString("timer", "off");
            timerBtn.setText(timer.equals("running") ? "⏱ Stop timer" : "⏱ Start timer");
            styleToggle(timerBtn, timer.equals("running"));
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
            applyCalibration(s);
            String k = s.optString("knock", "");
            knockStatus.setText(k.equals("ok") ? "● Knock sensor ready"
                    : k.equals("moving") ? "● The tank is moving: knocks are ignored until it stands still"
                    : k.equals("error") ? "● Knock sensor not answering, restarting it…"
                    : k.equals("none") ? "● No knock sensor found" : "");
            knockStatus.setTextColor(k.equals("ok") ? 0xFF40D070 : k.equals("moving") ? 0xFFFFB050 : 0xFFFF6060);
            if (s.has("tapg") && !tapBar.isPressed()) {
                double g = s.optDouble("tapg", 0.3);
                tapBar.setProgress((int) Math.round(g * 100) - 10);
            }
        } finally {
            applying = false;
        }
    }

    static String speciesName(String key) {
        for (Object[] sp : SPECIES) if (sp[0].equals(key)) return (String) sp[1];
        return key;
    }

    static String days(double d) {
        return d < 1 ? String.format(Locale.US, "%.0f hours", d * 12) : String.format(Locale.US, "%.1f days", d);
    }

    void applyGame(JSONObject g) throws Exception {
        coins = g.optInt("coins", 0);
        coinsLabel.setText("🪙 " + coins + (coins == 1 ? " coin" : " coins"));
        gameInfo.setText("Game day " + String.format(Locale.US, "%.1f", g.optDouble("day", 0))
                + "  ·  plants growing for " + days(g.optDouble("plants", 0))
                + "\nOne game day = 12 hours the tank is switched on.");
        JSONArray fish = g.optJSONArray("fish");
        if (fish == null) fish = new JSONArray();
        fishCount = fish.length();
        fishHeader.setText("YOUR FISH  ·  " + fishCount + " OF " + MAX_FISH);
        noFish.setVisibility(fishCount == 0 ? View.VISIBLE : View.GONE);
        boolean pir = g.optBoolean("pir", false);
        int living = 0, worth = 0;
        hasStarter = false;
        for (int i = 0; i < MAX_FISH; i++) {
            FishCard c = cards.get(i);
            if (i >= fish.length()) { c.root.setVisibility(View.GONE); continue; }
            JSONObject f = fish.getJSONObject(i);
            c.root.setVisibility(View.VISIBLE);
            String species = f.optString("s", "starter");
            boolean starter = species.equals("starter");
            hasStarter |= starter;
            c.state = f.optString("st", "ok");
            c.value = f.optInt("val", 0);
            c.nameNow = f.optString("n", "");
            boolean dead = c.state.equals("dead");
            if (!dead) { living++; worth += c.value; }
            c.title.setText((dead ? "💀 " : "") + c.nameNow + "  ·  " + speciesName(species));
            if (!c.name.hasFocus()) c.name.setText(c.nameNow);
            double hun = f.optDouble("hun", 0);
            if (dead) {
                c.info.setText("Died of hunger. Remove the skeleton to make room for a new fish.");
                c.info.setTextColor(0xFFFF8080);
            } else {
                c.info.setText("Age " + days(f.optDouble("age", 0)) + "  ·  worth " + c.value + " coins"
                        + (c.state.equals("starving") ? "\nVery hungry: feed it soon or it dies!" : "\nHunger"));
                c.info.setTextColor(c.state.equals("starving") ? 0xFFFFB050 : DIM);
            }
            // hunger bar: green when fed, red near starving
            float h = (float) Math.max(0, Math.min(1, hun));
            ((LinearLayout.LayoutParams) c.hungerFill.getLayoutParams()).weight = h;
            ((LinearLayout.LayoutParams) c.hungerRest.getLayoutParams()).weight = 1 - h;
            c.hungerFill.setBackground(rounded(h > 0.75f ? 0xFFFF5050 : h > 0.5f ? 0xFFFFB050 : 0xFF40D070, 4));
            ((View) c.hungerFill.getParent()).setVisibility(dead ? View.GONE : View.VISIBLE);
            ((View) c.hungerFill.getParent()).requestLayout();
            c.color = f.optString("c", "");
            c.swatchRow.setVisibility(starter && !dead ? View.VISIBLE : View.GONE);
            for (View sw : c.swatches) markSwatch(sw, sw.getTag().equals(c.color));
            c.piranhaBtn.setVisibility(dead ? View.GONE : View.VISIBLE);
            c.piranhaBtn.setText("Piranha: eat (+" + c.value + ")");
            enable(c.piranhaBtn, !pir);
            c.removeBtn.setText(dead ? "Remove skeleton" : "Remove");
            enable(c.removeBtn, !pir);
        }
        piranhaAllBtn.setText(pir ? "The piranha is hunting…" : "🐟 Piranha: eat all (+" + worth + " coins)");
        enable(piranhaAllBtn, !pir && living > 0);
        boolean full = fishCount >= MAX_FISH;
        storeInfo.setText(full ? "The tank is full (3 fish). Remove a fish or let the piranha eat one to make room."
                : (MAX_FISH - fishCount) + " of 3 places free. Prettier fish are worth more and grow in value faster.");
        for (Button b : buyBtns) enable(b, !full && coins >= (int) b.getTag());
        starterBtn.setVisibility(hasStarter ? View.GONE : View.VISIBLE);
        enable(starterBtn, !full);
    }

    void enable(Button b, boolean on) {
        b.setEnabled(on);
        b.setAlpha(on ? 1f : 0.4f);
    }

    void confirm(String title, String msg, String yes, Runnable r) {
        new android.app.AlertDialog.Builder(this)
                .setTitle(title).setMessage(msg)
                .setPositiveButton(yes, (d, w) -> r.run())
                .setNegativeButton("Cancel", null)
                .show();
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
        knockHint = text("", 13, DIM, false);
        knockHint.setPadding(0, dp(10), 0, 0);
        tank.addView(knockHint);

        LinearLayout food = card("FOOD");
        foodCard = food;
        LinearLayout feedRow = row();
        feedBtn = button("Feed", 0xFFFFB050, v -> send(mode.equals("dog") ? "feed 1" : "feed 4"));
        feedLotBtn = button("Feed a lot", 0xFFFF8A30, v -> send(mode.equals("dog") ? "feed 3" : "feed 10"));
        feedRow.addView(feedBtn, weight(1, 0));
        feedRow.addView(new View(this), new LinearLayout.LayoutParams(dp(10), 1));
        feedRow.addView(feedLotBtn, weight(1, 0));
        food.addView(feedRow);
        TextView hint = text("Fish must eat at least once per game day (12 hours switched on).", 13, DIM, false);
        hint.setPadding(0, dp(10), 0, 0);
        food.addView(hint);
        controls.addView(food);

        buildGameCards();

        dogCard = card("PLAY WITH THE DOG");
        LinearLayout dr = row();
        dr.addView(button("🎾 Throw the ball", 0xFFD8F040, v -> send("knock side")), weight(1, 0));
        dogCard.addView(dr);
        dogCard.setVisibility(View.GONE);
        controls.addView(dogCard);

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
        knockStatus = text("", 14, DIM, true);
        knockStatus.setPadding(0, dp(8), 0, 0);
        sensor.addView(knockStatus);
        LinearLayout sr = row();
        sr.setPadding(0, dp(10), 0, 0);
        sr.addView(button("Test: top", 0xFFB9C3E6, v -> send("knock top")), weight(1, 0));
        sr.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        sr.addView(button("Side", 0xFFB9C3E6, v -> send("knock side")), weight(1, 0));
        sr.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        sr.addView(button("Twice", 0xFFB9C3E6, v -> send("knock double")), weight(1, 0));
        sensor.addView(sr);
        calStartBtn = button("🎯 Calibrate knocks", ACCENT, v -> startCalibration());
        LinearLayout.LayoutParams cbp = new LinearLayout.LayoutParams(-1, dp(50));
        cbp.setMargins(0, dp(10), 0, 0);
        sensor.addView(calStartBtn, cbp);
        calResult = text("", 13, DIM, false);
        calResult.setPadding(0, dp(8), 0, 0);
        sensor.addView(calResult);
        buildCalPanel(sensor);
        controls.addView(sensor);

        message = text("", 13, DIM, false);
        message.setPadding(dp(4), dp(14), 0, 0);
        controls.addView(message);

        setContentView(scroll);
    }

    void buildCalPanel(LinearLayout parent) {
        calPanel = new LinearLayout(this);
        calPanel.setOrientation(LinearLayout.VERTICAL);
        calPanel.setBackground(rounded(0xFF1F2A4C, 14));
        calPanel.setPadding(dp(14), dp(12), dp(14), dp(14));
        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(-1, -2);
        pp.setMargins(0, dp(10), 0, 0);
        calTitle = text("", 19, TEXT, true);
        calHelp = text("", 14, DIM, false);
        calHelp.setPadding(0, dp(6), 0, dp(10));
        calCounter = text("", 30, ACCENT, true);
        calCounter.setGravity(Gravity.CENTER);
        calPanel.addView(calTitle);
        calPanel.addView(calHelp);
        calPanel.addView(calCounter);
        LinearLayout r = row();
        r.setPadding(0, dp(12), 0, 0);
        calRedo = button("Redo", 0xFFB9C3E6, v -> {
            if (calIndex >= 0) send("cal " + CAL_STEPS[calIndex]);
        });
        calNext = button("Next", ACCENT, v -> nextCalStep());
        Button cancel = button("Cancel", 0xFFFF8080, v -> {
            send("cal cancel");
            endCalibration();
        });
        r.addView(cancel, weight(1, 0));
        r.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        r.addView(calRedo, weight(1, 0));
        r.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        r.addView(calNext, weight(1, 0));
        calPanel.addView(r);
        calPanel.setVisibility(View.GONE);
        parent.addView(calPanel, pp);
    }

    void startCalibration() {
        if (!connected) { send("cal start"); return; }   // shows "connect first"
        send("cal start");
        calWaitingResult = false;
        showCalStep(0, 0);
        calPanel.setVisibility(View.VISIBLE);
        calStartBtn.setVisibility(View.GONE);
        calResult.setText("");
        // step 1 measures for 3 seconds on its own
        for (int i = 3; i >= 1; i--) {
            int left = i;
            ui.postDelayed(() -> { if (calIndex == 0) calCounter.setText(left + " …"); }, (3 - i) * 1000L);
        }
        ui.postDelayed(() -> { if (calIndex == 0) nextCalStep(); }, 3000);
    }

    void showCalStep(int i, int n) {
        calIndex = i;
        calTitle.setText("Step " + (i + 1) + " of 4: " + CAL_TITLE[i]);
        calHelp.setText(CAL_HELP[i]);
        if (i == 0) {
            calCounter.setText("3 …");
            calNext.setVisibility(View.INVISIBLE);
            calRedo.setVisibility(View.INVISIBLE);
            return;
        }
        calNext.setVisibility(View.VISIBLE);
        calRedo.setVisibility(View.VISIBLE);
        calCounter.setText(n + " of " + CAL_TARGET[i] + (n >= CAL_TARGET[i] ? "  ✓" : ""));
        enable(calNext, n >= 3);
        calNext.setText(i == 3 ? "Finish" : "Next");
    }

    void nextCalStep() {
        if (calIndex < 0) return;
        if (calIndex == CAL_STEPS.length - 1) {
            send("cal done");
            calWaitingResult = true;
            calTitle.setText("Working it out…");
            calHelp.setText("");
            calCounter.setText("");
            calNext.setVisibility(View.INVISIBLE);
            calRedo.setVisibility(View.INVISIBLE);
            return;
        }
        send("cal " + CAL_STEPS[calIndex + 1]);
        showCalStep(calIndex + 1, 0);
    }

    void endCalibration() {
        calIndex = -1;
        calPanel.setVisibility(View.GONE);
        calStartBtn.setVisibility(View.VISIBLE);
    }

    // The tank reports the step it is recording and how many knocks it heard.
    void applyCalibration(JSONObject s) {
        String step = s.optString("cal", "off");
        int n = s.optInt("calN", 0);
        String res = s.optString("calres", "");
        String msg = s.optString("msg", "");
        if (calWaitingResult && step.equals("off")) {
            calWaitingResult = false;
            endCalibration();
            if (msg.startsWith("err")) calResult.setText("Calibration failed: " + msg.substring(4) + ". Please try again.");
            else calResult.setText("✓ Calibrated. " + res.replace("calibrated: ", ""));
            calResult.setTextColor(msg.startsWith("err") ? 0xFFFF8080 : 0xFF40D070);
            return;
        }
        if (calIndex > 0 && step.equals(CAL_STEPS[calIndex])) showCalStep(calIndex, n);
        if (calIndex < 0 && !step.equals("off")) send("cal cancel");   // left over from an earlier session
        if (calIndex < 0 && calResult.getText().length() == 0 && !res.isEmpty()) {
            calResult.setText("Last calibration: " + res.replace("calibrated: ", ""));
            calResult.setTextColor(DIM);
        }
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
        timerBtn = button("⏱ Start timer", ACCENT, v -> send("timer"));
        LinearLayout.LayoutParams tp = new LinearLayout.LayoutParams(-1, dp(48));
        tp.setMargins(0, dp(14), 0, 0);
        clockCard.addView(timerBtn, tp);
        styleToggle(timerBtn, false);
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

    void buildGameCards() {
        gameCard = card("AQUARIUM");
        coinsLabel = text("🪙 0 coins", 26, 0xFFFFD040, true);
        gameCard.addView(coinsLabel);
        gameInfo = text("", 13, DIM, false);
        gameInfo.setPadding(0, dp(4), 0, dp(10));
        gameCard.addView(gameInfo);
        LinearLayout r = row();
        r.addView(button("✂ Trim plants", 0xFF60D080, v -> send("trim")), weight(1, 0));
        gameCard.addView(r);
        piranhaAllBtn = button("🐟 Piranha: eat all", 0xFFFF6060, v -> confirm("Release the piranha?",
                "It eats every living fish in the tank. You get their value in coins.", "Release",
                () -> send("piranha all")));
        LinearLayout.LayoutParams pp = new LinearLayout.LayoutParams(-1, dp(52));
        pp.setMargins(0, dp(10), 0, 0);
        gameCard.addView(piranhaAllBtn, pp);
        gameCard.setVisibility(View.GONE);
        controls.addView(gameCard);

        // overview of the fish in the tank: one entry per fish
        fishCards = card("YOUR FISH");
        fishHeader = (TextView) fishCards.getChildAt(0);
        noFish = text("No fish in the tank. Buy one in the store below, or add a free starter fish.", 14, DIM, false);
        fishCards.addView(noFish);
        fishCards.setVisibility(View.GONE);
        controls.addView(fishCards);
        for (int i = 0; i < MAX_FISH; i++) addFishCard(i);

        storeCard = card("STORE");
        storeInfo = text("", 13, DIM, false);
        storeInfo.setPadding(0, 0, 0, dp(8));
        storeCard.addView(storeInfo);
        for (Object[] sp : SPECIES) {
            if (((int) sp[2]) == 0) continue;
            LinearLayout row = row();
            row.setPadding(0, dp(6), 0, dp(6));
            LinearLayout t = new LinearLayout(this);
            t.setOrientation(LinearLayout.VERTICAL);
            t.addView(text((String) sp[1], 17, TEXT, true));
            t.addView(text("Starts at " + sp[3] + " coins, +" + sp[4] + " every day", 13, DIM, false));
            row.addView(t, new LinearLayout.LayoutParams(0, -2, 1));
            String key = (String) sp[0];
            Button b = button("🪙 " + sp[2], 0xFFFFD040, v -> send("buy " + key));
            b.setTag(sp[2]);
            row.addView(b, new LinearLayout.LayoutParams(dp(96), dp(46)));
            storeCard.addView(row);
            buyBtns.add(b);
        }
        starterBtn = button("Add a free starter fish", 0xFFB9C3E6, v -> send("starter"));
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(-1, dp(48));
        sp.setMargins(0, dp(10), 0, 0);
        storeCard.addView(starterBtn, sp);
        TextView note = text("Starter fish are free and start at 0 coins, +1 a day. Only one at a time.", 13, DIM, false);
        note.setPadding(0, dp(8), 0, 0);
        storeCard.addView(note);
        storeCard.setVisibility(View.GONE);
        controls.addView(storeCard);
    }

    void addFishCard(int i) {
        FishCard c = new FishCard();
        c.index = i;
        c.root = card(null);
        c.root.setBackground(rounded(0xFF1F2A4C, 14));
        ((LinearLayout.LayoutParams) c.root.getLayoutParams()).setMargins(0, i == 0 ? 0 : dp(10), 0, 0);
        c.title = text("Fish " + (i + 1), 20, TEXT, true);
        c.root.addView(c.title);
        c.info = text("", 13, DIM, false);
        c.info.setPadding(0, dp(4), 0, dp(4));
        c.root.addView(c.info);
        LinearLayout bar = new LinearLayout(this);
        bar.setBackground(rounded(0xFF0F1630, 4));
        c.hungerFill = new View(this);
        c.hungerRest = new View(this);
        bar.addView(c.hungerFill, new LinearLayout.LayoutParams(0, -1, 0));
        bar.addView(c.hungerRest, new LinearLayout.LayoutParams(0, -1, 1));
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(-1, dp(8));
        bp.setMargins(0, 0, 0, dp(10));
        c.root.addView(bar, bp);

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

        c.swatchRow = row();
        c.swatchRow.setPadding(0, dp(14), 0, dp(2));
        for (String hex : PALETTE) {
            View v = new View(this);
            v.setTag(hex);
            markSwatch(v, false);
            v.setOnClickListener(x -> send("color " + c.index + " " + hex));
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(0, dp(30), 1);
            p.setMargins(dp(3), 0, dp(3), 0);
            c.swatchRow.addView(v, p);
            c.swatches.add(v);
        }
        c.root.addView(c.swatchRow);

        LinearLayout ar = row();
        ar.setPadding(0, dp(12), 0, 0);
        c.piranhaBtn = button("Piranha: eat", 0xFFFF6060, v -> confirm("Feed " + c.nameNow + " to the piranha?",
                "You get " + c.value + " coins for it.", "Release", () -> send("piranha " + c.index)));
        c.piranhaBtn.setTextSize(14);
        c.removeBtn = button("Remove", 0xFFB9C3E6, v -> {
            if (c.state.equals("dead")) send("remove " + c.index);
            else confirm("Remove " + c.nameNow + "?", "It leaves the tank. You get no coins for it.", "Remove",
                    () -> send("remove " + c.index));
        });
        c.removeBtn.setTextSize(14);
        ar.addView(c.piranhaBtn, weight(1, 0));
        ar.addView(new View(this), new LinearLayout.LayoutParams(dp(8), 1));
        ar.addView(c.removeBtn, weight(1, 0));
        c.root.addView(ar);
        c.root.setVisibility(View.GONE);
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
