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

Yalnızca **tek** bir bilgisayarda denendi (2026-12-01).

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
