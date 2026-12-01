# Sürücüsüz enjeksiyon — Secure Boot / HVCI / TPM açıkken (3.3.3)

Sorun: Windows 11'de Secure Boot açılınca VBS/HVCI da devreye giriyor ve
kernel'deki **her** çalıştırılabilir sayfa imza kontrolünden geçiyor. Mevcut
yöntem (`orelia-mapper.exe` + imzasız `orelia-ioctl.sys`) elle map edilen kod
çalıştırdığı için HVCI altında bugcheck ediyor / hiç yüklenmiyor.

Çözüm: **kernel'e hiç dokunmamak.** 3.3.3, Secure Boot veya HVCI açık
gördüğünde otomatik olarak sürücüsüz "renderer proxy" moduna geçiyor.

## Neden çalışıyor

`UnityPlayer.dll` `d3d11.dll`'den **sadece iki fonksiyon** import ediyor:

```
D3D11CreateDevice
D3D11On12CreateDevice
```

`d3d11.dll` bir **KnownDLL değil**, yani Windows DLL aramasında oyun klasörü
System32'den önce gelir. Oyun klasörüne konan `d3d11.dll`, Unity'nin yüklediği
sürüm olur. Bu proxy iki export'u gerçek `%SystemRoot%\System32\d3d11.dll`'e
iletir ve aynı klasördeki `RobRunInternal.dll`'i yükler.

Bu yol:
- kernel sürücüsü kullanmaz → HVCI/VBS engellemez,
- imzasız kernel kodu yüklemez → Secure Boot etkilenmez,
- `VirtualAllocEx` / `CreateRemoteThread` / `WriteProcessMemory` kullanmaz →
  EAC'nin handle kısıtlamaları devreye girmez,
- `%TEMP%`'e hiçbir şey açmaz, mapper/enjektör süreci çalıştırmaz.

Not: **ReShade şu an aynı mekanizmayla (`dxgi.dll`) bu oyunda EAC altında
çalışıyor** — yani oyun klasöründen yüklenen imzasız bir renderer proxy'si
şu anki EAC tarafından engellenmiyor. Bu, yolun çalıştığının canlı kanıtı.

## Zamanlama

Payload, süreç başında değil, **ilk `D3D11CreateDevice` çağrısından sonra**
yükleniyor (proxy içinde bir event ile). Yani menü modülü, Unity'nin penceresi
ve grafik cihazı hazır olduğunda devreye giriyor — enjeksiyonun normalde
denk geldiği an. Doğrulama: test host'unda payload çağrıdan önce yüklenmedi,
çağrıdan hemen sonra yüklendi.

## Loader nasıl davranıyor

`SchwaINTERNAL.exe` açılışta şunları okuyor:

- `HKLM\SYSTEM\CurrentControlSet\Control\SecureBoot\State\UEFISecureBootEnabled`
- `HKLM\SYSTEM\CurrentControlSet\Control\DeviceGuard\Scenarios\HypervisorEnforcedCodeIntegrity\Enabled`

Biri `1` ise sürücü yolu hiç denenmez; proxy modu çalışır:

1. Oyun kapalı değilse "Close ROB RUN first" uyarısı (dosya değiştirileceği için).
2. Steam kütüphaneleri taranır (`HKCU\Software\Valve\Steam\SteamPath`,
   `HKLM\...\Valve\Steam\InstallPath`, `libraryfolders.vdf`) ve
   `steamapps\common\Rob Run` bulunur.
3. Varsa gerçek `d3d11.dll` → `d3d11.dll.spbak` olarak yedeklenir.
4. Proxy `d3d11.dll` + `RobRunInternal.dll` oyun klasörüne yazılır.
5. Oyun Steam üzerinden başlatılır, pencere öne alınır.
6. `%LOCALAPPDATA%\RobRunInternal\entry.log` izlenir; `bootstrap running` /
   `worker created` görülünce "Menu loaded" denir ve loader kapanır.
7. 3 dakika içinde menü gelmezse hata kartı + panele Critical kaydı.

Loader artık menü yüklendikten ~9 sn sonra kendini kapatıyor; heartbeat gizli
PowerShell script'inde (bkz. `INTERNAL-BAN-DIAGNOSIS.md`).

## Komut satırı

```
SchwaINTERNAL.exe --game-dir     oyun klasörü + SB/HVCI durumu
SchwaINTERNAL.exe --proxy-on     proxy dosyalarını kur (oyunu başlatmaz)
SchwaINTERNAL.exe --proxy-off    proxy dosyalarını kaldır, yedeği geri koy
```

Sürücü yolu hâlâ çalışan bir makinede proxy'yi zorlamak için:
`set SCHWA_FORCE_PROXY=1` sonra loader'ı çalıştır.

## Bilinen sınırlar / riskler

- Dosyalar oyun klasöründe **kalıcı** durur (her açılışta yeniden kurmaya gerek
  yok). Kaldırmak için `--proxy-off`.
- EAC gelecekte oyun klasöründeki `d3d11.dll`'in hash'ini kontrol ederse bu yol
  kapanır. Şu an ReShade kanıtı bunun yapılmadığını gösteriyor.
- Menü modülü normal `LoadLibrary` ile yükleniyor; artık "gizli modül" değil,
  süreç modül listesinde görünür. Tespit riski kabul edildi (kullanıcı kararı:
  "ban zaten her türlü yeriz").
- Kernel sürücüsü kullanılmadığı için `orelia-mapper`/`ioctl-injector` riskleri
  (BAN-RISK-AUDIT #1, #2) bu modda tamamen devre dışı.
- Restricted sunucular TPM 2.0 + Secure Boot istiyor; bu mod orada da çalışır,
  ama TPM tabanlı donanım banı riski ekranda ayrı bir konu (daha önce anlatıldı).

## Build

```
SchwaInternal\proxy\build_proxy.bat     -> proxy\out\d3d11.dll
copy proxy\out\d3d11.dll payloads\
SchwaInternal\build.bat                 -> build\SchwaINTERNAL.exe (3.3.3)
```

Sürüm 3.3.4.0, 9 648 640 bayt,
SHA-256 `8F04FA1D362C957173DC5B5EBC1C7CC4522123EDA6BF63292D0A6B3AFAA59A05`.


## 3.3.4 — yeni açılış animasyonu (giriş UI)

Loader açılınca dört state'lik bir açılış akışı oynuyor (DrawIntro +
IntroTick mantığı, T_LOGGING 1.5 s, T_LOGO 3.2 s, T_UI 4.4 s):

| state | süre | ekranda |
| --- | --- | --- |
| 0 | 0 – 1.5 s | koyu mavi arka plan, Hello, <USERNAME> fade-in (hafif cyan halo) |
| 1 | 1.5 – 3.2 s | yazı Logging... olur, yanında neon cyan dönen spinner |
| 2 | 3.2 – 4.4 s | logo fade-in + %90 → %100 zoom, başlık ve alt yazı belirir |
| 3 | 4.4 s sonrası | lisans kartı, key kutusu, buton, alt bilgiler alpha ile açılır |

Animasyon WM_TIMER 1 (40 ms) ile yürüyor ve her öğe kendi alpha'sıyla
hesaplanıyor (FadeColor, EaseOut, EaseInOut). UI katmanı ayrı bir
32bpp ARGB bitmap'e çizilip ColorMatrix ile kompozit ediliyor, bu yüzden
state 2 → 3 geçişi kesme değil yumuşak fade. Intro bitene kadar key kutusu
gizli ve etkileşim kapalı; bitince kutu görünür ve odak ona geçer.
Spinner DrawSpinner içinde düz GDI+ elipslerle çiziliyor (asset yok).
Test için SCHWA_AUTO_KEY env değişkeni intro'yu atlar.