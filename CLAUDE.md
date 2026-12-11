# ax201-userspace: devam notu

Intel AX201 Wi-Fi kartını Windows'ta kendi UMDF sürücümüz ve kullanıcı alanı
programımızla sürüp iPhone ile AirDrop yapmak; hedef: Wi-Fi kopmadan. Ayrıntılar:
`docs/research-notes.tr.md` (her denemenin sonucu), `docs/wifi-client-plan.md`
(aşamalar), `docs/app-plan.md` (uygulama), `README.md` / `README.tr.md`.

## Durum (2026-12-11)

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

* Hata 1450 (boş 2 MB bellek bloğu yok): bilgisayarı gerçekten "Yeniden başlat".
* `python` PATH'te olmayabilir:
  `%LOCALAPPDATA%\Programs\Python\Python313\python.exe`. `python -I` komşu
  modülleri bulamaz.
* PowerShell 5.1 betikleri ASCII kalmalı.
