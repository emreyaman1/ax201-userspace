# ax201-userspace: devam notu

Intel AX201 Wi-Fi kartını Windows'ta kendi UMDF sürücümüz ve kullanıcı alanı
programımızla sürüp iPhone ile AirDrop yapmak; hedef: Wi-Fi kopmadan. Ayrıntılar:
`docs/research-notes.tr.md` (her denemenin sonucu), `docs/wifi-client-plan.md`
(aşamalar), `docs/app-plan.md` (uygulama), `README.md` / `README.tr.md`.

## Durum (2026-12-14)

### Uygulama "ödünç alma" ile çalışıyor (14 Aralık: kuruldu, iki fotoğraf geldi)

* Hizmet `app/src/Radio/BorrowService.cs`: kart Windows'ta kalır; yakındaki iPhone
  AirDrop açınca (BLE, >= -70 dBm) ya da uygulamadan "iPhone'a gönder" denince
  karta geçilir, aktarım bitince Intel sürücüsüne doğrudan dönülür. `LinkService`
  (kendi Wi-Fi istemcimiz) üründe artık kullanılmıyor.
* Uygulama açık değilse (10-20 sn'de bir yazdığı "buradayım" kesilirse) kart
  alınmaz. Kayıtlı ağ = dosya + `HKLM\SOFTWARE\Microsoft\WlanSvc\Interfaces`
  kayıtları (`ProfileList`); yalnız dosya kopyalamak YETMİYOR (14 Aralık'ta
  görüldü). İkisi aynı adla taşınır (`SavedNetworks.cs`, `wifi-networks.ps1`);
  aynı yöntemle sistemdeki 29 kayıt geri getirildi, Windows hepsini listeliyor
  (okul girişiyle bağlanmak henüz denenmedi).
* Kartsız kontroller: `axdrop.exe --check <klasör>` 230/230. Paket:
  `%USERPROFILE%\axdrop-dist\AXDrop` (`install.cmd`; `-DryRun` denendi).
* Kurulu program gerçek kartta: bilgisayar telefonda ~7 sn'de göründü (önce 26);
  internet kesintisi 1. aktarım ~50 sn, 2. aktarım ~31 sn; aktarımdan sonra
  geri gelmesi 11-13 sn (en büyük sabit pay). 29 kayıtlı ağ iki geçişte de
  korundu.
* Artıklar ve hız (14 Aralık gece): her geçiş 2 gizli
  "Wi-Fi Direct" aygıtı + eski bağdaştırıcı kayıtları bırakıyordu; `Leftovers.cs`
  her geri vermeden sonra temizliyor. Geri verirken `wlansvc` baştan durduruluyor,
  önceki ağa hemen bağlanılıyor (`Wlan.cs`); adım süreleri `wifi.log`'da.
  Kuruldu ve art arda iki telefonsuz geçişle denendi: kart 2-3 sn'de hazır,
  ~6 sn'de geri verildi, bir sonraki aktarıma hemen hazır (`fwboot --stay` belleği
  elinde tutuyor; önceki kurulumda bu ~3 dk sürüyordu), internet kesintisi
  ~17-20 sn (3 sn'lik sahte aktarım dahil, hotspot ağında), 29 ağ korundu, aynı
  ağa dönüldü. 85 gizli aygıt + 127 eski kayıt silindi; her geçişten sonra
  çıkanlar da siliniyor. Gerçek telefonla bir fotoğraf: duyuldu -> kaydedildi
  9,6 sn (2,6 sn'si kişinin seçmesi), kaydedildi -> ağa bağlandı 8,9 sn.
* Geri verme kısaltıldı (kartta denendi: 5-5,5 sn -> 3,1-3,3 sn): yeni
  bağdaştırıcı kimliği sürücü bitmeden okunup kayıtlar yazılıyor, `wlansvc`
  `sc start` ile beklenmeden başlatılıyor; döngü 50 ms, dosya sonrası 0,5 sn.
* Aynı denemede sorun: ilk bağlanma isteği erken gidip başarısız oluyor (8002,
  Windows 3 sn sonra kendi bağlanıyor) ve yeni bağdaştırıcı önceki 2,4 GHz
  yerine zayıf bir 5 GHz noktasını seçiyor (-85 dBm, dakikalarca teklemek).
  Düzeltme kuruldu, iki geçişte de aynı erişim noktasına döndü; aktarım sonu ->
  internet 13 sn ve 24 sn (yurtta sinyal o sırada her yayında %20-31; geçiş
  yokken de 40 bağlantıdan 5'i başarısızdı, yani teklemenin çoğu sinyalden).
  Kayıtlarda kendi hatam: `Wlan.Join` 600 ms'de vazgeçip bekleyen isteği iptal
  ediyordu. Artık erişim noktası duyulana kadar bekleniyor (`Wlan.Hears`) ve
  istek yinelenmiyor; kuruldu ve bir geçişle denendi: tek istek, hata yok, aynı
  erişim noktası, 40 bağlantıda 0 hata. Aktarım sonu -> ağa katıldı ~8 sn,
  internet ~11,7 sn. Kalan süre: sürücü yüklemesi ~3 sn, yeni bağdaştırıcının
  yayınları taraması ~4 sn, adres sonrası ~3,5 sn. `--check` 232/232.
  Denenmedi: okul ağlarında geçiş sonrası giriş.
* Yeniden başlatma denemesi (14 Aralık): fotoğraf geldi (3 MB, yükleme 7,3 sn,
  kaydedildi -> ağda ~7 sn). Açılış satırı çalışıyor ama Windows onu oturumdan
  ~1 dk sonra işletiyor (Shell-Core 9707); o denemede pencere daha önce elle
  açılmıştı. Açılışta `wifi.log`: kart kilidi (`Global\axdrop-wifi-card`)
  "access denied" (zararsız, düzeltilmedi). İkinci ödünç almada telefon hiç
  bağlanmadı (nedeni bilinmiyor); AirDrop pencereden kapatıldı.
* Yazı ve bağlantı (14 Aralık): gelen her şey yazıysa (.txt) ya da bağlantıysa
  (.url) panoya kendiliğinden kopyalanıyor (`TableModel.Copy`,
  `Words.TextToPaste`); dosya da İndirilenler'de kalıyor. `--check` 236/236,
  `airdrop/tests` 86/86. Gerçek telefonla denendi: iPhone düz yazıyı `.txt`
  dosyası (`public.plain-text`, /Upload) olarak gönderiyor, kopyalama çalıştı
  (kullanıcı onayladı; kaydedildi -> ağa katıldı ~9 sn). Bağlantı (internet
  sayfası) telefonla denenmedi.
* Yurt ağında dış adrese ping güvenilir ölçü değil (bir kez 15/15 cevapsızken
  web çalışıyordu).

### Güncel (12 Aralık gecesi): donanım denemelerinin özeti

* Açık 2.4 GHz ağ (11. kanal): bağlanma, internet, AirDrop (1,4 MB, 2,6 sn) tamam.
  Eve uğrama (`LinkPeek`, awdld yaması) kartta henüz denenmedi.
* WPA2 (iPhone hotspot, 6. kanal, ortak kanal): bağlanma 2 sn, ping 10/10, DNS, web,
  15 Mbit/s tamam. İlk bağlantıda firmware 3 kez çöktü (LMAC `ADVANCED_SYSASSERT`
  0x4216, son komut TX_CMD, ~4 sn sonra); program yeniden bağlanınca düzeliyor.
  Çöküş kaydı artık yazılıyor (`DumpErrorTable`). Kullanıcı hotspot'la AirDrop'u
  denemek istemedi.
* Yurt ağı (açık, yalnız 5 GHz, kanallar 40/60/140, sinyal ~-86 dBm, büyük ihtimalle
  giriş sayfalı): rastgele MAC'le ağ bizi hemen atıyor (neden 8); Windows'un o ağdaki
  MAC'iyle (`-RealMac`) atmıyor ama internet gelmedi (giriş sayfası?). Okul ağları:
  kurumsal girişli (EAP) ağlar yapılmadı. 5 GHz'den AirDrop'a atlayışta firmware çöküyor:
  o zaman ziyaret eve uğramadan geçer.
* TUZAK (bulundu, düzeltildi): `build.ps1` `axprobe-build`'i siler; eski denemelerin
  20 dk'lık bekçisi bayrağı bulamayıp sonraki denemenin programlarını öldürüyordu.
  Bayraklar artık `%USERPROFILE%\axprobe-flags`.
* `hwtest.ps1`: `-ConnectOnly`, `-RealMac`, `-LoginPause`, `-NoSplit`, `-Borrow`
  (kart Windows'ta kalır, yalnız AirDrop aktarımında ödünç alınır; her ağda, şifresiz;
  internet o sırada kesilir: 14 Aralık ölçümü 73 sn, araştırma notlarında). Radyo
  programı `@stuck`/`@crash` ofsetini yazar (`axprobe-build\fwboot.map`).

### Devam notu (11 Aralık akşamı, kullanım limiti bitince)

Her zaman açık bağlantı yazıldı (`docs/always-on-plan.md`: `src/link.h`,
`src/linkmode.h`, uygulama + hizmet, WPA2; kurulum betiği henüz çalıştırılmadı).
Gerçek kartta `hwtest.ps1` (açık ağ, 11. kanal; WPA2 kartta henüz denenmedi): bağlanma, internet
(8,1 Mbit/s), AirDrop (1,4 MB, 2,6 sn) ve Wi-Fi'ın geri gelmesi **başarılı**.
Aşağıdaki eski maddeler bu çalışmadan öncesine ait; sonda güncellenecek.

Sorun: AirDrop ziyareti boyunca (~36 sn) internet tamamen duruyordu. Düzeltme
yazıldı, testler ve derleme geçti, **gerçek kartta denenmedi**: awdld, iPhone'un
6. kanalda olmadığı anlarda "kanal 0" gönderiyor
(`patches/awdld-share-radio.patch`; `build-awdld.ps1` uyguluyor, awdld derlendi)
ve kart o sürede eve dönüyor (`LinkPeek`).

Sırada:
1. `test/link_test.c`: ziyaret sırasında eve uğrama testi.
2. `LinkService`: BLE uyandırması yalnız yakın telefonlar için (ör. -80 dBm).
3. `hwtest.ps1`: ilk AirDrop'tan sonra da ping; kullanıcı onayıyla yeni deneme
   (aktarım sırasında ping kaybı azaldı mı).
4. Başarılıysa kurulum ve uçtan uca kontrol, README ve araştırma notları.
   6. kanaldaki erişim noktası durumu yeni kodla henüz denenmedi.

Gerçek donanımda çalıştı (her biri en az bir kez):

* AirDrop alma ve gönderme (betikle; bu kipte Wi-Fi kapalı).
* Kartın kendi Wi-Fi istemcisi: açık ağa katılma, DHCP, ping; Windows'un Wintun
  sanal kartı üstünden internet kullanması (10 Mbit/s).
* **Birleşik mod:** erişim noktası 11. kanaldayken kart istasyon olarak bağlı,
  AirDrop için 6. kanala geçip 1,8 MB fotoğrafı eksiksiz aldı, geri döndü,
  internet sürdü (`probe.ps1 -Together -OnChannel 11`).

Açık sorunlar:

* 5 GHz (kanal 52) açık bir ağda erişim noktası ilişkilendirmeden ~2 sn sonra
  bizi atıyor (neden kodları 8, 6, 6, 7), ARP cevapsız. Gerçek MAC adresi
  kullanma yaması (`ReadRealMac`, `src/station.h`) o ağda henüz denenmedi.
* Birleşik denemenin başındaki internet sınaması "General failure" veriyor
  (büyük ihtimalle sanal kart yeni hazırken deneniyor; doğrulanmadı).
* Erişim noktası zaten 6. kanaldaysa AirDrop sırasında interneti duraklatmaya
  gerek yok.
* awdld `SET_CHANNEL` istiyor (iPhone'un kanal dizisi ağırlıkla 44/149).

Yapılmadı: WPA2/WPA3, DHCP yenileme, yeniden bağlanma, bilgisayar açılırken
belleği ayırıp bekleyen hizmet, `app/` uygulamasına bağlama, HT/VHT hızları.

**Sıradaki karar (henüz seçilmedi):** uygulamaya bağlamak (önerilen: açık ağda
hemen günlük kullanım sağlar) ya da önce WPA2 (ev ağlarının çoğu için şart).

## Çalışma kuralları

* Yerel commit sormadan; GitHub'a push yalnızca kullanıcı isteyince.
* Donanım denemeleri her seferinde kullanıcı onayıyla: Wi-Fi geçici olarak
  bizim sürücümüze geçer; kullanıcı yönetici iznine "Evet" der, pencerede `E`
  yazar. Pencerenin içine tıklanırsa Windows "Seç" kipinde programı dondurur.
* Kayıtlara, commit'lere ve belgelere ağ adı, adres ya da kişisel bilgi
  yazılmaz. `sonuc*.txt` git'e girmez. Alınan fotoğraflar açılmaz.

## Komutlar

* `build.ps1` -> `%USERPROFILE%\axprobe-build` (sürücü ve araçlar).
* `probe.ps1 -Station` (ağa katıl), `-Hop` (kanal ziyareti), `-Bridge` (Windows
  interneti), `-Together [-OnChannel N]` (AirDrop + internet). `restore.ps1`:
  bir şey takılırsa Wi-Fi'ı geri verir.
* `make-package.ps1` (önce `build-awdld.ps1`); uygulama kontrolleri:
  `axdrop.exe --check <klasör>`.
* Donanımsız testler: `test/dot11_test.c`, `test/netproto_test.c` (`cl /W4 /WX`).
* `fetch-firmware.ps1` Intel firmware'ini indirir (git'te yok).
* .NET 10 SDK: `%USERPROFILE%\dotnet-sdk` (PATH'te değil). AWDL programı ve
  güvenlik duvarı betiği: `%USERPROFILE%\awdl-build\winawdl` (`probe.ps1` buna
  bağlı). OpenBSD `iwx` kaynakları: `ref/` (git'te yok).

## Tuzaklar

* Hata 1450 (boş 2 MB bellek bloğu yok, ~1 gün açık kalınca): `fwboot` Windows'un
  önbelleğini boşaltıp yeniden dener (14 Aralık'ta yeniden başlatmadan tuttu).
  Yine olmazsa bilgisayarı gerçekten "Yeniden başlat".
* Claude uygulamasının içinden `%LOCALAPPDATA%\axdrop` okunursa 2 Aralık'tan
  kalma özel bir kopya görünür (ayar, `engine.log`); gerçeği Terminal sekmesinden
  okunur.
* Kurulum Claude uygulamasının içinden başlatılınca açılış ayarı
  (`HKCU\...\Run`, `AXDrop`) gerçek kayda değil özel kopyaya gider: açılışta
  program başlamazdı. 14 Aralık'ta Terminal sekmesinden yazıldı; yeniden
  kurulumdan sonra oradan doğrula.
* `python` PATH'te olmayabilir:
  `%LOCALAPPDATA%\Programs\Python\Python313\python.exe`. `python -I` komşu
  modülleri bulamaz.
* PowerShell 5.1 betikleri ASCII kalmalı.
