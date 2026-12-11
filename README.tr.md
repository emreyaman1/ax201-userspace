# ax201-userspace

Intel **AX201** Wi-Fi çipini, kendi çekirdek sürücümüzü yazmadan, Windows'ta
sıradan bir programdan sürme denemesi.

Uzak hedef: iPhone ile Windows arasında bilgisayarın kendi Wi-Fi çipiyle
AirDrop uyumlu dosya aktarımı. **Henüz dosya aktarmıyor.** Erken aşamada bir
araştırma kodu.

## Durum

| Adım | Ne | Durum |
|---|---|---|
| 1 | Çipin kimlik bilgilerini okumak | Çalışıyor |
| 2 | Çipin iç yazılımını yükleyip "çalışıyorum" cevabı almak | Çalışıyor |
| 3 | Çipin iç yazılımına komut gönderip cevap almak | Çalışıyor |
| 4 | Havadaki mesajları dinlemek (iPhone'un AirDrop sinyali dahil) | Çalışıyor |
| 5 | Mesaj göndermek (modemler cevap veriyor) | Çalışıyor |
| 5b | Gelen mesajlara "aldım" onayı vermek | Başlanmadı |
| 6a | iPhone ile AWDL ağına katılmak (winawdl'nin hazır programıyla) | Çalışıyor (henüz dosya aktarımı yok) |
| 6b | Sanal ağ kartı, AirDrop katmanı: iPhone'dan fotoğraf almak | Çalışıyor (tek fotoğraf, tek deneme) |
| 6c | iPhone'a resim göndermek (Bluetooth ile uyandırma, telefonda kabul) | Çalışıyor (tek resim, tek deneme) |
| 6d | 5 GHz kanalları, hız, kullanışlı arayüz | Başlanmadı |

Alma ve gönderme birer kez çalıştı; hız ve kullanım kolaylığı açık.

### Wi-Fi kapanmadan AirDrop (üzerinde çalışılıyor)

Tek Wi-Fi çipiyle, Windows'un sürücüsü çipi tuttuğu sürece AirDrop ile normal
Wi-Fi bağlantısı birbirini dışlıyor. Seçilen çıkış yolu: bu sürücüyü aynı
zamanda bir Wi-Fi istemcisi yapmak (plan: [docs/wifi-client-plan.md](docs/wifi-client-plan.md)).

| Aşama | Ne | Durum |
|---|---|---|
| W1-W3 | Kart, Windows'un sürücüsü olmadan **şifresiz** bir ağa katılıyor, DHCP'den adres alıyor, yönlendiriciye ping atıyor | Çalışıyor (tek deneme) |
| W6a | Bağlıyken ağın kanalından AirDrop kanalına (6) gidip dönmek: iPhone'un AWDL çerçeveleri duyuluyor, bağlantı 25 sn yokluğu kaldırıyor | Çalışıyor (tek deneme) |
| W4 | Windows interneti kartın kendi bağlantısından kullanıyor (Wintun sanal kartı): ping, DNS, HTTPS, 8 MB 6 sn | Çalışıyor (tek deneme) |
| W6b | AirDrop ile bağlantı birlikte (ortak donanım adresi, kanal zamanlayıcı) | Kart Wi-Fi istemcisiyken 2,5 MB fotoğraf alındı (tek deneme, ağ 6. kanalda); kanal değiştirmeli denemeyi betik yarıda kesti |
| W5 | WPA2 ağları | Başlanmadı |
| W7 | Hız, yeniden bağlanma, DHCP yenileme, açılışta bellek hizmeti, uygulamaya bağlama | Başlanmadı |

`app/` pencere uygulamasını (winawdl'nin MIT lisanslı çatalı), `installer/` onun
kurucusunu içerir; henüz Wi-Fi istemcisine bağlı değiller.

Yalnızca **tek** bir bilgisayarda denendi (2026-12-01 ve 2026-12-02).

## Uyarılar

* **Mavi ekran, donma ve veri kaybı mümkün.** Önce işlerini kaydet.
* Deneme sırasında Wi-Fi kapanır, sonunda geri verilir.
* Deneme betiği geçici bir sertifikayı güvenilenler listesine ekler ve iş
  bitince siler.
* "Sayfaları bellekte kilitle" iznini `Administrators` grubuna kendin vermen
  gerekir (`secpol.msc` → Yerel İlkeler → Kullanıcı Hakları Ataması). İşin
  bitince aynı yerden kaldır.
* Bir şey ters giderse `restore.ps1` çalıştır.

Kurulum ve komutlar için [README.md](README.md). Araştırma notları:
[docs/research-notes.tr.md](docs/research-notes.tr.md).
