# Controller slave: game input (ESP32)

Membaca joystick digital (up/down/left/right) dan push button (pressed), lalu mengirim statusnya ke controller (`../controller`, WT32-ETH01) lewat SPI. Controller meneruskannya ke server sebagai HTTP POST JSON.

```mermaid
flowchart LR
  IN[Joystick + button] --> S[controller_slave<br/>ESP32, SPI master]
  S -- SPI link_proto --> C[controller<br/>WT32-ETH01]
  C -- HTTP POST JSON --> SRV[Server]
```

Slave menyusun body JSON sendiri dan mengirimnya lewat SPI. Controller hanya memeriksa framing (`{...}`, maks 242 byte) dan meneruskannya ke server byte demi byte. Untuk menambah/mengganti field cukup ubah string JSON di slave; controller tidak perlu di-flash ulang.

## Payload JSON

Diterima server dari controller:

```http
POST <CONFIG_CONTROLLER_SERVER_URL>
Content-Type: application/json

{"sensor":"game","value":17,"session":4611686018427387904}
```

| Field | Tipe JSON | Range | Diisi oleh | Arti |
|---|---|---|---|---|
| `sensor` | string | bebas | slave (`SENSOR_NAME` di `src/main.c`) | Identitas device, saat ini `"game"` |
| `value` | integer | 0–31 | slave | Bitmask status tombol (tabel di bawah) |
| `session` | integer | 0 – 9223372036854775807 | slave | Acak, dibuat baru setiap slave boot |

### `value`: bitmask status

Bit bernilai 1 berarti tombol sedang ditekan atau joystick sedang ke arah itu.

| Bit | Nilai | Status | Pin slave |
|---|---|---|---|
| 0 | 1 | `up` | GPIO25 |
| 1 | 2 | `down` | GPIO26 |
| 2 | 4 | `left` | GPIO27 |
| 3 | 8 | `right` | GPIO13 |
| 4 | 16 | `pressed` | GPIO32 |

Bit 5–31 selalu 0.

| `value` | Arti |
|---|---|
| `0` | semua dilepas |
| `1` | up |
| `8` | right |
| `16` | pressed |
| `17` | up + pressed |
| `5` | up + left (diagonal) |

Decode:

```python
def decode(value: int) -> dict:
    return {
        "up":      bool(value & 1),
        "down":    bool(value & 2),
        "left":    bool(value & 4),
        "right":   bool(value & 8),
        "pressed": bool(value & 16),
    }
```

```js
const decode = (v) => ({
  up: !!(v & 1), down: !!(v & 2), left: !!(v & 4), right: !!(v & 8), pressed: !!(v & 16),
});
```

### Kapan pesan dikirim

- Pesan dikirim **hanya saat status berubah** (edge), bukan secara periodik. Setiap pesan berisi status lengkap kelima tombol, bukan hanya tombol yang berubah.
- Pesan pertama setelah boot selalu dikirim (status awal, biasanya `value: 0`).
- Input di-debounce 20 ms dan dibaca setiap 5 ms.
- Kalau pengiriman ke controller gagal (timeout 200 ms), slave mencoba lagi dengan status **terbaru**. Status sementara yang berubah dalam waktu itu bisa terlewat; status akhirnya tetap terkirim.

### Catatan untuk server

- **Status bersifat absolut.** Server cukup menyimpan `value` terakhir per `sensor`. Pesan duplikat (pengiriman *at-least-once* dari controller) aman diproses ulang karena hasilnya sama.
- **Jangan deduplikasi hanya dengan `sensor` + `session`.** Dalam satu sesi ada banyak pesan dengan `session` yang sama, sehingga deduplikasi seperti itu akan membuang semua input setelah yang pertama.
- **`session` berubah = slave reboot.** Reset status game di server saat `session` berubah.
- **Presisi `session` di JavaScript:** nilainya bisa melebihi `Number.MAX_SAFE_INTEGER` (2^53−1). Parse sebagai BigInt/string (misalnya `json-bigint`) jika nilainya perlu dibandingkan secara tepat. Python `json` aman.
- Urutan pesan dijaga oleh slave → controller → server, jadi pesan yang datang belakangan adalah status terbaru.

## Wiring

### Input (aktif low)

Tiap tombol/arah dihubungkan antara pin dan GND. Pull-up internal sudah aktif, tidak perlu resistor.

| Status | GPIO |
|---|---|
| up | 25 |
| down | 26 |
| left | 27 |
| right | 13 |
| pressed | 32 |

### SPI ke controller

| Sinyal | Slave ESP32 | Controller WT32-ETH01 |
|---|---|---|
| MOSI | GPIO23 | GPIO15 |
| MISO | GPIO19 | GPIO4 |
| SCLK | GPIO18 | GPIO14 |
| CS | GPIO5 | GPIO32 |
| READY | GPIO4 (input) | GPIO33 |
| GND | GND | GND |

Protokol frame SPI dijelaskan di `../controller/README.md`. `components/link_proto` dan `components/spi_link_master` adalah salinan dari project controller; jika di sana berubah, salin ulang.

## Build & flash

```sh
pio run -t upload -t monitor
```

Log saat tombol ditekan:

```
I game: up=1 down=0 left=0 right=0 pressed=1
```

`W game: send failed: ESP_ERR_TIMEOUT` berarti controller belum memberi READY. Cek kabel READY/GND dan pastikan controller sudah menyala.
