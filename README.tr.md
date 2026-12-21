# AXDrop (ax201-userspace)

**Bilgisayarın kendi Wi-Fi kartıyla iPhone ile Windows arasında AirDrop.**

AXDrop, Intel Wi-Fi 6 **AX201** kartını sıradan programlardan sürer: küçük bir
kullanıcı kipi sürücüsü kullanır, kendi çekirdek sürücüsü yoktur. Ek donanım
gerekmez.

[English](README.md)

**Durum (Aralık 2026): geliştirildiği tek bilgisayarda çalışan bir araştırma
projesi.** Bitmiş bir ürün değil; hazır indirilecek bir kurulum dosyası yok.

## Bugün ne yapıyor

Gerçek donanımda, gerçek bir iPhone ile denendi:

| | Şu ana kadar denenen |
|---|---|
| **iPhone → bilgisayar** | Kurulu uygulamayla: dört fotoğraf (4,2 MB'a kadar) ve bir metin, 14 Aralık 2026 |
| **Bilgisayar → iPhone** | Bir kez: üretilmiş bir deneme resmi, deneme betiğiyle ve Wi-Fi kapalıyken, 2 Aralık 2026 |
| **Wi-Fi bağlantın** | Uygulama kartı yalnız AirDrop için ödünç alır, sonra geri verir; Windows yeniden bağlanır |

Günlük kullanım şöyle tasarlandı: bilgisayarın yanında iPhone'da AirDrop'u aç,
bilgisayarı seç, bilgisayarda kabul et. Dosya İndirilenler klasörüne gelir;
metin ayrıca panoya kopyalanır.

## Henüz ne yapamıyor

* **Başka Wi-Fi kartlarında çalışmıyor.** Yalnız Intel AX201 (`8086:43F0`);
  Windows 11 kurulu tek bir bilgisayarda denendi.
* **Aktarım sırasında internet kesiliyor.** Her seferinde yaklaşık 20-50 saniye.
* **Güvenilirliği kanıtlanmadı.** Bir denemede iPhone hiç bağlanmadı; nedeni
  bilinmiyor.
* **Uygulamadan gönderme doğrulanmadı.** Uygulamada iPhone'a gönderme var ama
  gerçek telefonla sınanmadı.
* **Hızlı değil.** Süresi ölçülen denemelerde iPhone'dan saniyede yaklaşık
  0,3-0,6 MB (2,4 GHz, 6. kanal).
* **Güvenlik garantisi yok.** Araştırma aşamasında sürücü kodu: mavi ekran ya da
  donma mümkün.

## Denemek

Yalnız bilgisayarında AX201 varsa ve [riskleri](#çalıştırmadan-önce) kabul
ediyorsan. Programı kendin derleyip kurarsın: [Derleme ve
kurulum](#derleme-ve-kurulum). Bu adımlar yalnız geliştiricinin bilgisayarında
çalıştırıldı.

## Nasıl çalışıyor

1. Bluetooth dinleyicisi, yakındaki bir iPhone'un AirDrop'u açtığını fark eder.
2. Uygulama kartı Intel'in Windows sürücüsünden alıp bizimkine verir.
3. Programımız Intel'in iç yazılımını karta yükleyip kartı çalıştırır. Üstünde
   bir AWDL programı (AWDL, AirDrop'un kullandığı Apple kablosuz bağlantısı) ve
   bir AirDrop motoru çalışır.
4. Aktarım bitince kart Intel'in sürücüsüne döner ve Windows yeniden bağlanır.
   Kayıtlı ağlar geçiş sırasında yedeklenip geri yüklenir.

## Ne bu projede yazıldı, ne hazır alındı

* **Bu projede yazılan:** AX201 kullanıcı kipi sürücüsü, kartı başlatıp çalıştıran
  program (açılış sırası OpenBSD'nin `iwx` sürücüsünü izler), bir Wi-Fi istemcisi,
  kartı ödünç alan hizmet ve bunların gerektirdiği kurucu ve uygulama
  değişiklikleri.
* **[winawdl](https://github.com/raph559/winawdl) projesinden:** yaklaşım (küçük
  bir aracı sürücü; kartı asıl yöneten sıradan bir program) ile MIT lisansıyla
  pencere uygulaması, Python AirDrop motoru, Bluetooth yayın betiği ve kurucunun
  temeli. Hepsi AX201'in gerektirdiği yerlerde uyarlandı.
* **AWDL programı:** winawdl'nin OWL tabanlı `awdld` programı (GPL-3.0). Bu depoda
  değil; bir betik indirir, yamamızı uygular ve derler.

Ayrıntı: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Hangi parça nereye kadar geldi

Hepsi aynı bilgisayarda, 2026 yılında.

| Parça | Donanımdaki sonuç | Tarih |
|---|---|---|
| Intel'in iç yazılımını bir programdan başlatıp komut göndermek | Çalışıyor; sonraki her adım buna dayanıyor | 1 Aralık |
| Havayı dinlemek (Apple'ın AWDL mesajları dahil) ve mesaj göndermek | Çalışıyor | 1 Aralık |
| Wi-Fi kapalıyken AirDrop | 2 MB'lık bir fotoğraf alındı, bir deneme resmi gönderildi; birer kez | 1-2 Aralık |
| Kendi Wi-Fi istemcimiz, şifresiz ağ: bağlanma, adres alma, Windows'un internete bunun üstünden çıkması (10 Mbit/s) | Çalışıyor, tek deneme | 2 Aralık |
| Kendi istemcimiz ve AirDrop birlikte, bağlantı korunarak | İki fotoğraf (2,5 ve 1,8 MB), iki deneme | 11 Aralık |
| Kendi istemcimiz, WPA2 şifreli telefon erişim noktası: web, 15 Mbit/s | Tek deneme; başta kartın iç yazılımı üç kez çöktü, sonra toparladı. Orada AirDrop denenmedi | 12 Aralık |
| Kendi istemcimiz, 5 GHz ağlar | Henüz çalışmıyor | |
| Kartı ödünç alan kurulu uygulama | [Yukarıya](#bugün-ne-yapıyor) bak | 14 Aralık |

Kurulu uygulama kendi Wi-Fi istemcimizi kullanmıyor: kartı ödünç aldığı için ağ
bağlantısı Windows'ta kalıyor. Okul ya da şirket girişi isteyen ağlar geçişten
sonra denenmedi.

### Donanım gerektirmeyen testler

`test\run.ps1` mesaj, ağ, WPA2 ve oturum açma kodunu, ayrıca bağlantının tamamını
benzetilmiş bir erişim noktasına karşı sınar (298 kontrol). AirDrop motorunun 86
Python testi var (`python -m unittest discover -s airdrop/tests`). Hepsi 21
Aralık 2026'da geçti.

## Çalıştırmadan önce

* **Mavi ekran, donma ve veri kaybı mümkün.** Kart, bir programın yönetiminde
  fiziksel belleğe yazıyor ve bunu sınırlayan bize ait bir koruma yok. Önce
  işlerini kaydet. Yeniden başlatmayı ya da onarmayı göze alamayacağın bir
  bilgisayarda çalıştırma.
* Bu sürücüyü kullanan herhangi bir yönetici programı, kartı bellekte istediği
  yere yönlendirebilir. Bu, tasarımın doğasında var.
* Kartın sürücüsü değişince Windows kayıtlı Wi-Fi ağlarını bırakıyor. Uygulama
  bunları saklayıp geri yüklüyor (denemelerde 29 ağ korundu); yine de
  kaybetmemen gereken şifreleri başka bir yerde de tut.
* Wi-Fi geri gelmezse diye internete çıkmanın başka bir yolu hazır olsun.
* Sürücüyü barındıran sürecin kendisi çökerse bu durum ele alınmıyor. Aktarım
  sırasında uyku ya da hazırda bekletme denenmedi.
* Radyo kullanımı yasayla düzenlenir; bulunduğun yerin kurallarını bil.

## Derleme ve kurulum

Yukarıdaki kart (başka çip sürümleri reddedilir), 64 bit Windows (Windows 11
derleme 26300'de denendi) ve şunlar gerekir:

* Git ve .NET 10 SDK.
* Visual Studio 2022 Build Tools: masaüstü C++ araçları, CMake, Spectre korumalı
  kitaplıklar, Windows 11 SDK 26100 ve Windows Driver Kit derleme bileşeni.
* Windows Driver Kit 10.0.26100.

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--passive --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.CMake.Project --add Microsoft.VisualStudio.Component.VC.Runtimes.x86.x64.Spectre --add Microsoft.VisualStudio.Component.Windows11SDK.26100 --add Component.Microsoft.Windows.DriverKit.BuildTools --includeRecommended"
```

```powershell
winget install --id Microsoft.WindowsWDK.10.0.26100 -e
```

```powershell
winget install --id Microsoft.DotNet.SDK.10 -e
```

Depo klasöründe AWDL programını derle (yaklaşık 265 MB indirir ve her dosyayı
doğrular):

```powershell
powershell -ExecutionPolicy Bypass -File .\build-awdld.ps1
```

Sürücüyü ve uygulamayı derle:

```powershell
powershell -ExecutionPolicy Bypass -File .\make-package.ps1
```

Kur (yapacağı değişiklikleri listeler ve önce sorar):

```powershell
& "$env:USERPROFILE\axdrop-dist\AXDrop\install.cmd"
```

iPhone'da AirDrop'u **10 Dakika Boyunca Herkes** yap; iki cihazda da Bluetooth
açık olsun.

### Kurucu neleri değiştirir

Uygulamayı Program Files'a kopyalar; Intel'in iç yazılımını indirip doğrular;
bilgisayarında bir sertifika üretip sürücüyü imzalar, sertifikayı **Güvenilen Kök**
ve **Güvenilen Yayımcılar** listelerine ekler ve özel anahtarını siler;
Administrators grubuna **Sayfaları bellekte kilitle** iznini verir (bir kez oturumu
kapatıp açarsın); yalnız yerel bağlantı adresleri için iki güvenlik duvarı kuralı,
oturum açılınca arka plan hizmetini yönetici izniyle çalıştıran bir görev ve çökme
sonrası Wi-Fi'ı geri veren bir görev ekler; uygulamayı oturum açılışında başlatır
ve Başlat menüsüne ekler.
Ayrıca .NET Desktop Runtime 10 ve Python 3.10 ya da yenisini ister.
`uninstall.cmd` hepsini geri alır.

### Kurmadan donanımı denemek

Araştırma betikleri kartı alır, tek bir deneme yapar ve geri verir. Çıktıları
Türkçedir: `SONUC: BASARILI` başarı demektir. Yönetici izniyle çalıştırmadan önce
oku. Bunlar için **Sayfaları bellekte kilitle** iznini `Administrators` grubuna
kendin verirsin (`secpol.msc` → Yerel İlkeler → Kullanıcı Hakları Ataması).

| Betik | Ne yapar |
|---|---|
| `fetch-firmware.ps1` | Intel'in iç yazılımını indirir (depoda yok) |
| `build.ps1` | Sürücüyü ve araçları derler; sistemde bir şey değiştirmez |
| `probe.ps1` | Kartın kimlik bilgilerini okur |
| `boot.ps1` | İç yazılımı başlatır ve üç kanalı yoklar |
| `restore.ps1` | Bir şey ters giderse kartı Intel'in sürücüsüne geri verir |

## Daha fazlası

[Araştırma notları](docs/research-notes.tr.md) ·
[uygulama planı](docs/app-plan.md) · [Wi-Fi istemcisi planı](docs/wifi-client-plan.md) ·
[bağlantıyı koruma planı](docs/always-on-plan.md)

## Lisans

MIT, bkz. [LICENSE](LICENSE). Üçüncü taraf bildirimleri:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Bu bağımsız bir projedir; Apple ya da Intel ile bağlantısı yoktur, onlar
tarafından desteklenmez. AirDrop, Apple Inc.'in ticari markasıdır.
