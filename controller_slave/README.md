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

{"btn":"up","value":true,"session":4611686018427387904}
```

| Field | Tipe JSON | Range | Diisi oleh | Arti |
|---|---|---|---|---|
| `btn` | string | `up`, `down`, `left`, `right`, `pressed` | slave | Tombol/arah yang berubah |
| `value` | boolean | `true` / `false` | slave | `true` = ditekan, `false` = dilepas |
| `session` | integer | 0 – 9223372036854775807 | slave | Acak, dibuat baru setiap slave boot |

| `btn` | Pin slave |
|---|---|
| `up` | GPIO25 |
| `down` | GPIO26 |
| `left` | GPIO27 |
| `right` | GPIO13 |
| `pressed` | GPIO32 |

Contoh: up ditekan lalu dilepas menghasilkan dua pesan:

```json
{"btn":"up","value":true,"session":4611686018427387904}
{"btn":"up","value":false,"session":4611686018427387904}
```

### Kapan pesan dikirim

- Satu pesan per tombol yang **berubah** (ditekan atau dilepas), bukan periodik. Jika beberapa tombol berubah bersamaan, tiap tombol dikirim sebagai pesan terpisah secara berurutan (urutan `up`, `down`, `left`, `right`, `pressed`).
- Saat boot semua tombol dianggap dilepas; tombol yang sudah ditekan saat boot langsung dikirim sebagai `true`.
- Input di-debounce 20 ms dan dibaca setiap 5 ms.
- Kalau pengiriman ke controller gagal (timeout 200 ms), tombol itu dicoba lagi dengan status **terbaru**. Tekan-lepas singkat dalam waktu itu bisa terlewat; status akhirnya tetap terkirim.

### Catatan untuk server

- **Status per tombol bersifat absolut.** Server cukup menyimpan `value` terakhir per `btn`. Pesan duplikat (pengiriman *at-least-once* dari controller) aman diproses ulang karena hasilnya sama.
- **Jangan deduplikasi hanya dengan `btn` + `session`.** Dalam satu sesi ada banyak pesan dengan `btn` dan `session` yang sama, sehingga deduplikasi seperti itu akan membuang input berikutnya.
- **`session` berubah = slave reboot.** Reset semua tombol ke `false` di server saat `session` berubah.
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
I game: up=1
```

`W game: send up failed: ESP_ERR_TIMEOUT` berarti controller belum memberi READY. Cek kabel READY/GND dan pastikan controller sudah menyala.
