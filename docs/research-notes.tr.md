# Intel AX201 üzerinde Windows'ta AirDrop: sürücü araştırması

Tarih: 2026-11-21 (ilk araştırma). 1. ve 2. aşama 2026-12-01 tarihinde denendi, sonuçları aşağıda.

## Hedef makine (ölçüldü)
- Wi-Fi: Intel AX201 160MHz, PCI `VEN_8086 DEV_43F0 SUBSYS_00748086`, Intel sürücü 24.70.0.3, firmware D4.79
- `netsh wlan show wirelesscapabilities`: Network monitor mode, Promiscuous, IBSS: **Not supported**; Action Frame, Wi-Fi Direct: Supported
- Ayrıca: kablolu Ethernet (Realtek) bağlantı noktası var; kablo takılıysa Wi-Fi radyoya verilince internet kesilmez (testlerde kablo takılı değildi).

## Sonuç: Stok sürücüyle imkansız
AWDL, ham 802.11 kare gönderip almayı ve belirli zaman dilimlerinde belirli kanalda bulunmayı ister. Intel'in Windows sürücüsü bunu uygulamaya açmıyor (Intel destek forumu da bunu söylüyor).

## Örnek: winawdl (Realtek RTL8852CE)
Kernel sürücüsü yazmadan yapmışlar:
1. Küçük bir UMDF "register proxy" sürücüsü: kartın PCI register'larına uygulamadan erişim.
2. DMA belleği uygulama tarafında AWE (Address Windowing Extensions) ile ayrılıyor.
3. Kartı süren kod "devourer" (Realtek için userspace sürücü, GPL-2.0).
4. Üstünde OWL'dan türeme AWDL katmanı + Python AirDrop katmanı + Wintun sanal ağ kartı.
Kernel DMA Protection açıkken bile firmware yükleme çalışmış.

## Intel AX201 için eksik parça
devourer'ın Intel karşılığı yok. Yazılması gereken: Intel "gen2" PCIe taşıma katmanı (context info, firmware yükleme, komut/TX/RX kuyrukları), firmware komutları (ALIVE, PHY/MAC context, kanal, monitor/sniffer, TX komutu), AWDL için ACK'leri firmware'e yaptırma yolu.

## Referans kaynaklar (okunabilir, açık)
- Linux `iwlwifi` (GPL-2.0, çok büyük, tek doğruluk kaynağı)
- OpenBSD `iwx` (BSD lisans, çok daha küçük; AX200/AX201 destekliyor, monitor mode var; AX201 için test edilmemiş notu var)
- Intel firmware: kapalı ama dağıtımı serbest (linux-firmware)
- Owly: AX201'in Linux'ta çalıştığını gösteriyor, AMA yalnız "exclusive" modda: Wi-Fi kapalı, sadece kanal 6 (2.4 GHz), 2.4 MB fotoğraf 10-17 sn.

## Riskler
1. Firmware kapalı: monitor/enjeksiyon davranışı Linux'ta bile güvenilmez (AX200/201/210 enjeksiyon hata raporları var).
2. Owly'nin AX201 çözümü ad-hoc (IBSS) hücresi ile ACK vermek; Windows'ta bunu komutlarla bizim kurmamız gerekir.
3. Hız düşük olacak (kanal 6).
4. Sürücü imzası: proxy sürücü için yerel test sertifikası + güvenilir kök ekleme; kullanıcı yapmalı.
5. Hatalı DMA = bellek bozulması / mavi ekran riski.
6. Tek makine, tek kart: test için sadece bu PC.

## Aşama 1 sonucu (2026-12-01): BAŞARILI
`probe.ps1` (o sırada yalnız okuyan UMDF 2 sürücüsü) kuruldu, okudu, geri alındı. Intel sürücüsü (oem196.inf) geri geldi, deneme sertifikası kalmadı.

| Register | Değer |
|---|---|
| HW_IF_CONFIG (0x000) | 0x00880000 |
| GP_CNTRL (0x024) | 0x0c040000 |
| HW_REV (0x028) | 0x00000351 |
| HW_RF_ID (0x09c) | 0x0010a100 |

Yorum (OpenBSD `iwx` kaynağından doğrulandı): düzeltilmiş HW_REV 0x354 = QuZ, RF tipi 0x10A = HR2; firmware `QuZ-a0-hr-b0`.

Not: paketlenmiş (MSIX) uygulamalardan AppData altına yazılanlar özel bir klasöre yönlenir; derleme çıktısı `%USERPROFILE%\axprobe-build`.

## Aşama 2 sonucu (2026-12-01): BAŞARILI, ilk gerçek denemede
`boot.ps1`: Intel firmware'i (`QuZ-a0-hr-b0-77`, core74::3cda2a2c) kullanıcı modundan yüklendi.
- 66 ms: ALIVE kesme biti (CSR_INT bit 0) maske 0 iken göründü
- 112 ms: ALIVE mesajı, durum 0xCAFE; ardından kod 0xb1 bildirimi
- Durdurma: DMA durdu; Intel sürücüsü (oem196.inf) geri geldi; sertifika kalmadı

Öğrenilenler:
- Ön koşul: "Sayfaları bellekte kilitle" hakkı `Administrators` grubunda (kullanıcı elle ekledi; istenirse `secpol.msc`den kaldırılır).
- `AllocateUserPhysicalPages2` + `NONPAGED_LARGE`: sayaç 2 MB blok cinsinden, dizi girdisi bloğun ilk 4 KB çerçevesi. Eşleme: düz `MEM_PHYSICAL` bölgesi + 512 ardışık çerçeve.
- Kernel/HVCI ayarı değiştirmeden DMA çalıştı.
- WDK 26100: 64 bit MSBuild gerekli; derleme yolu kısa ve AppData dışında olmalı.

Referans: OpenBSD `iwx` (yükleyici bundan uyarlandı; dosya başında atıf var).

## Komut kuyruğu sonucu (2026-12-01 akşamı): BAŞARILI
`boot.ps1`: ALIVE sonrası komut kuyruğu 0 üzerinden:
- `INIT_EXTENDED_CFG` (grup 0x02, kod 0x03) ve `NVM_ACCESS_COMPLETE` (0x0c/0x00) cevaplandı
- `INIT_COMPLETE` bildirimi (kod 0x04) geldi
- `NVM_GET_INFO` (0x0c/0x02): 468 bayt; NVM sürümü 0x1230, anten maskeleri TX 0x3 / RX 0x3, 2.4 ve 5 GHz, n/ac/ax
- Tüm akış kart başlatıldıktan sonra yaklaşık 235 ms

Öğrenilenler:
- 2 MB blok bulunamayabiliyor (hata 1450, ~24 saatlik açık kalmada art arda). Çözüm: yalnız 1 blok kullanmak, alım tamponlarını 4 KB sayfalardan yapmak, belleği sürücü kurulumundan **önce** alıp tutmak.
- 14 Aralık 2026: ~24 saat açık kalmış bilgisayarda 60 sn boyunca blok bulunamadı. Çalışma kümeleri, değiştirilmiş liste ve bekleme listesi boşaltılınca (`NtSetSystemInformation`, RAMMap'in yaptığı) hemen bulundu; yalnız bekleme listesini boşaltmak yetmedi. Yeniden başlatmaya gerek kalmadı (`MakeRoom`, `src/fwboot.c`).
- Hızlı Başlangıç ile "Kapat" gerçek yeniden başlatma değil (Kernel-Boot olay 27, tür 0x1).

Sıradaki: PHY/MAC bağlamı komutlarıyla monitor (sniffer) modda kare almak.

## Dinleme (monitor) sonucu (2026-12-01 gece): BAŞARILI, ilk denemede
Kanal 6, 15 saniye, yanında AirDrop paylaşım ekranı açık bir iPhone:
- 3116 paket (179 bozuk): yönetim 262 (beacon 1, probe 48, action 207), kontrol 2211, veri 643
- 13 farklı gönderici, en güçlü sinyal -21 dBm
- **205 Apple AWDL action frame** (vendor 00:17:F2, tip 8)

Komut sırası (OpenBSD iwx monitor yolu): TX_ANT, BT_CONFIG, SOC_CONFIGURATION, TEMP_REPORTING_THRESHOLDS, MCC_UPDATE, SCAN_CFG, BEACON_FILTERING, PHY_CONTEXT(ekle), RLC_CONFIG, MAC_CONTEXT(listener), BINDING, ADD_STA, PHY_CONTEXT(2 zincir), RLC_CONFIG.
Firmware 77'de: PHY_CONTEXT v4, RLC_CONFIG v2, SCAN_CFG v5, ultra-high band yeteneği açık.

Açık sorular: neden yalnız 1 beacon sayıldı; sık gelen `0xf5` (grup 0x05) bildirimi; AWDL paketlerinin hangi cihazdan geldiği doğrulanmadı.

Sıradaki: TX kuyruğu (SCD_QUEUE_CONFIG) ve kare gönderme; AWDL için ACK ve zamanlama.

## Gönderme (TX) sonucu (2026-12-01 gece): BAŞARILI, ilk denemede
- `SCD_QUEUE_CONFIG` v3 ile kuyruk 1 açıldı (monitor sta 2, TID 15, 256 girdi)
- Kanal 1/6/11'de toplam 15 probe request: firmware 15/15 başarılı (durum 0x01)
- Bize adresli probe response: 1 + 1 + 9 = 11 (ACK vermediğimiz için tekrarlar dahil olabilir)
- TX_CMD notif v7, rate_n_flags v2 (anten A, 1 Mbps CCK), byte count tablosu girdisi dword cinsinden

Açık sorular: beacon neredeyse hiç sayılmıyor; kanal 1'de 3 sn içinde yalnız 1 paket.

Sıradaki: (a) gelen unicast karelere donanımın ACK vermesi, (b) AWDL senkronizasyonu ve kanal dizisi (OWL, GPL-3.0; winawdl üst katmanları bir seçenek), (c) IPv6 için sanal ağ kartı, (d) AirDrop (OpenDrop, GPL-3.0) ve BLE uyandırma.

## 6. adım için inceleme: winawdl üst katmanları (2026-12-01 gece)
İncelenen sürüm: raph559/winawdl `0db70315`.

Mimari: `radio` süreci (GPL-2.0, Realtek) ile `awdld` (OWL tabanlı, GPL-3.0) ayrı süreçler; aralarında MIT lisanslı `radio/radio_link.h` pipe protokolü. 6 mesaj: HELLO, RX, TX, SET_CHANNEL, SET_BSSID_FILTER, SET_ADDRESS. AirDrop katmanı (Python, MIT) `awdl0` (Wintun) arayüzünü kullanıyor.

Sonuç: AX201 için yalnız "radio" tarafını (pipe sunucusu) kendi programımızda yazarsak `awdld` ve AirDrop katmanı değiştirilmeden, **ayrı program** olarak kullanılabilir. Bu depoya yalnız `radio_link.h` (MIT bildirimiyle) ve gerekirse MIT lisanslı Python dosyaları kopyalanabilir; GPL dosyaları kopyalanmaz.

Radyo tarafının gerekleri: HELLO (sürüm 3, kanal, genişlik); RX = 10 baytlık radiotap (bayraklar + sinyal) + kare; TX = istemcinin radiotap + FCS'siz kare; gelen unicast karelere **ACK** (zorunlu: referansta ACK'siz tekrar oranı %85, aktarımlar takılıyor); ~7 yeniden deneme. Block ack, hız merdiveni, toplulaştırma yalnız hız için. AWDL kanalı 6, 44 ya da 149.

ACK için ipucu: Owly (Linux), Intel kartlarda ACK'i AWDL BSSID'li (00:25:00:ff:94:73) bir ad-hoc hücresiyle aldırıyor. Bizde karşılığı: listener yerine IBSS türü MAC bağlamı denemek (doğrulanmadı).

Aşamalar:
- 6a. ACK deneyi: bize adresli karelerde "retry" bayrağı oranını ölç (listener), sonra IBSS bağlamıyla tekrarla. En büyük risk.
- 6b. Pipe sunucusu; doğrulama: `awdld` bağlanır ve iPhone'u eş olarak görür.
- 6c. Wintun `awdl0` + güvenlik duvarı; AirDrop Python katmanı; BLE uyandırma.
- 6d. Hız: block ack, hız seçimi, toplulaştırma.

Gerekecek indirmeler (henüz yapılmadı): MinGW-w64 GCC ve CMake bağımlılıkları (`awdld` derlemesi), OWL kaynağı, Wintun, Python paketleri.

## ACK deneyi sonucu (2026-12-01 gece): kısmen
`boot.ps1` çipi 3 kez sıfırdan başlatıp (dinleyici, istasyon, ad-hoc) kanal 11 ve 1'de 10'ar probe request gönderdi.

| Ayar | Sonuç |
|---|---|
| dinleyici (MAC tipi 2) | 20/20 gönderildi; bize 18 cevap, 18'i de farklı mesaj; 9'unda retry biti |
| istasyon (tip 5, bağlanmamış) | firmware hiçbir kare göndermedi (TX raporu yok), hiçbir şey alınmadı. Muhtemelen oturum koruması (time event) olmadan kanalda kalmıyor |
| ad-hoc (tip 4) | ADD_STA sırasında firmware hatası (CSR_INT 0x82000000); büyük olasılıkla beacon şablonu vb. gerekli |

Yorum (kesin değil): dinleyicide hiçbir mesaj iki kez gelmedi (18/18 farklı). ACK verilmeseydi gönderen aynı kareyi tekrar tekrar yollar, aynı sıra numarasıyla birden çok kopya görürdük. Retry bitli 9 karenin ilk denemesi kaçırılmış, tekrarı alınıp onaylanmış olabilir. Yani **dinleyici modunda donanım ACK veriyor olabilir**. Kesin kanıt gerçek iPhone trafiğinde (winawdl'nin ölçüsü: bize giden veri karelerinde retry oranı) gelecek.

Sıradaki: `radio` süreci (pipe sunucusu, MIT `radio_link.h`) + Python test istemcisiyle AWDL karelerini pipe üzerinden görmek; sonra `awdld`.

## Hat sunucusu sonucu (2026-12-01 gece): BAŞARILI
`serve.ps1`: kart kanal 6'da dinleyici olarak ayakta, `\\.\pipe\winawdl-radio` hattında winawdl'nin `radio_link.h` protokolüyle sunuldu; Python test istemcisi bağlandı.
- HELLO (sürüm 3, kanal 6, 20 MHz) alındı; yaklaşık 940 paket / 8 sn iletildi
- Hat üzerinden `SET_ADDRESS` (MAC bağlamı MODIFY çalıştı) ve 20 probe request `TX` ile gönderildi: **bize adresli 19 cevap, hiçbirinde retry biti yok** (önceki deneyde %50). ACK'in çalıştığına ikinci ipucu
- `SET_BSSID_FILTER` (AWDL hücresi 00:25:00:ff:94:73): süzgeçten 64 paket geçti, 63'ü AWDL
- 40 sn'de 475 AWDL action frame duyuldu (iPhone AirDrop ekranı açıkken)
- İstemci ayrılıp sunucu yeniden istemci beklemeye döndü, sorun yok

Çözüldü (ikinci çalıştırma): düzeltilmiş test AWDL karelerinin **tamamında** (187/187 ve süzgeçte 195/195) sonda 4 baytlık sağlama toplamı (FCS) olduğunu gösterdi; kart kareleri bu şekilde veriyor. Sunucu artık radiotap bayrağına FCS-sonda (0x10) yazıyor, istemci kırpıyor. Gönderilen kareler FCS'siz.

## AWDL programı sonucu (2026-12-01 gece): BAŞARILI
`awdl.ps1`: winawdl'nin değiştirilmemiş `awdld` programı (OWL tabanlı, GPL-3.0) kart sunucumuza bağlandı (`-n`: sanal ağ kartı yok, `-r`: adresler gizli). 60 saniyelik oturumda:
- HELLO sürüm 3 kabul edildi; 3 Apple eşi bulundu, kanal sırası alındı (6/149, 6/44)
- Senkronizasyon ağacına katıldı: "sync master is now …, peers 3, sync tree mac-1 -> mac-3"
- ~1400 AWDL action frame alındı, **~1440 action frame kartımızdan gönderildi**, hiçbiri reddedilmedi
- Veri karesi yok (aktarım denenmedi); başlangıçta 4 "unhandled frame (-3)" uyarısı
- Kart sunucusu `SET_CHANNEL` (awdld'nin kanal geçişi isteği) desteklemiyor, kanal 6'da sabit

Yani AWDL protokolü Windows'ta Intel AX201 üzerinde çalışıyor. Kalanlar: Wintun `awdl0` arayüzü (sürücü kurar), güvenlik duvarı kuralları, AirDrop (Python) katmanı, gerekirse BLE uyandırma, 5 GHz kanallar (44/149) için kanal geçişi.

## AirDrop alma sonucu (2026-12-01/02 gece): BAŞARILI
`airdrop.ps1` (ikinci deneme; ilkinde alıcı Python `-I` kipi yüzünden hiç açılmamıştı): Wintun `awdl0` + 2 güvenlik duvarı kuralı geçici eklendi, `awdld` + winawdl `receiver.py` çalıştı.
- iPhone ("10 dakika herkes") alıcıyı mDNS ile buldu, `/Discover`, `/Ask`, `/Upload` tamamlandı
- **Bir JPEG fotoğraf alındı: 2.023.397 bayt, duyurulan boyutla birebir**, geçerli JPEG başı/sonu; yaklaşık 4 saniyede (~0,5 MB/s). Görüntü açılmadı
- Bize adresli 1600 kareden yalnızca 70'i retry bitli (%4): donanım ACK'i çalışıyor (winawdl'de ACK'siz referans %85)
- Temizlik doğrulandı: firewall kuralları, Wintun sürücüsü, `awdl0`, sertifika kalmadı
- Alıcı dosyaları sormadan kabul ediyor (onay soran kısım winawdl'nin ayrı uygulamasında)

Sıradaki: iPhone'a gönderme (BLE ile iPhone'u uyandırmak), 5 GHz kanalları (44/149; `SET_CHANNEL` desteği), hız (block ack, toplulaştırma, hız merdiveni), onay soran arayüz.

## AirDrop gönderme sonucu (2026-12-02 gece): BAŞARILI
`airdrop-send.ps1`: Bluetooth radyosu açıkken BLE yayını başladı ("Bluetooth beacon on"), iPhone ~2 sn'de bulundu, telefonda "Kabul Et" denince 183 KB'lık üretilmiş test resmi gönderildi (0,1 MB/s, yaklaşık 2 sn).
- İlk gönderme denemesi başarısızdı: Windows Bluetooth radyosu **Kapalı** olduğundan BLE yayını `Aborted` oldu (Apple kimliği ya da yük biçimi fark etmedi; kimlik 0xFFFF de abort etti). Betik artık Bluetooth kapalıysa Wi-Fi'a dokunmadan durur
- Temizlik yine doğrulandı (awdl0, kurallar, Wintun, sertifika yok)

Açık işler: 5 GHz kanalları (44/149; `SET_CHANNEL`), hız (block ack, toplulaştırma, hız merdiveni: şimdi 6 Mbit/s OFDM sabit), onay soran arayüz, kurulumun sadeleştirilmesi.

## Wi-Fi istemcisi sonucu (2026-12-02 akşam): BAŞARILI, ilk gerçek denemede (W2 + W3)
Amaç: AirDrop sırasında Wi-Fi'ın kapanmaması için kartta kendi Wi-Fi istemcimizi yazmak (`docs/wifi-client-plan.md`). İlk deney şifresiz (açık) bir ağda, 2,4 GHz kanal 11, `probe.ps1 -Station`:
- Kart, Windows'un sürücüsü olmadan **istasyon** (Wi-Fi istemcisi) olarak başlatıldı: PHY bağlamı, MAC bağlamı (tür: istasyon), bağlama, erişim noktası kaydı, yönetim kuyruğu, oturum koruması (OpenBSD iwx'in `iwx_auth` sırası). Hepsini firmware ilk seferde kabul etti.
- Kimlik doğrulama KABUL (durum 0), iliştirme KABUL (durum 0); sonra MAC bağlamı "iliştirilmiş" olarak güncellendi.
- DHCP teklifi ve onayı geldi (kira 2 gün, yönlendirici var, 4 DNS), yönlendiricinin donanım adresi ARP ile öğrenildi, **4 pingin 4'ü cevaplandı**.
- 12 gönderilen çerçevenin 12'si firmware tarafından kabul edildi (başarısız 0), bize adresli 7 çerçeveden hiçbiri "tekrar" işaretli değil: kart bu kipte alındı onayını (ACK) düzgün veriyor.
- Hızlar: yönetim ve veri çerçeveleri en düşük zorunlu hızda (1 Mbit/s CCK) gönderildi; hız merdiveni (TLC) henüz yok.
- Ağ adı ve adresler kayda yazılmadı. Temizlik doğrulandı (sürücü silindi, sertifika kalmadı, Wi-Fi geri geldi).
- Not: ilk deneme boş 2 MB bellek bloğu bulunamadığı için (hata 1450) başlamadı; Wi-Fi'a dokunulmadan durdu, gerçek yeniden başlatmadan sonra aynı komut sorunsuz çalıştı.

Sıradaki: W4 (Windows'un bu bağlantıyı Wintun ile kullanması), W6b (AWDL programını bu bağlantıyla birlikte çalıştırmak), W5 (WPA2).

## Kanal değiştirme sonucu (2026-12-02 akşam): BAŞARILI (W6a)
Bağlantı kurulduktan sonra kart ağın kanalından (11) AirDrop kanalına (6) gidip geri döndü; gitmeden "uyuyorum", dönünce "uyandım" boş çerçevesi (güç tasarrufu biti) gönderildi:
- Kanal değiştirme komutu: gidiş 19-31 ms, dönüş 16-48 ms.
- 6. kanalda kalırken (0,8 sn ve 8 sn) iPhone'un AirDrop çerçeveleri duyuldu: 9 çerçeve (3'ü AWDL), sonra 127 çerçeve (35'i AWDL); son çerçevenin kanalı 6, yani kart gerçekten o kanala geçmiş.
- Her dönüşten sonra yönlendirici pinge cevap verdi (4/4 ve 4/4, bir tanesinde geciken eski cevap yüzünden 5/4), ayrılma (deauth) çerçevesi gelmedi: **bağlantı 8 sn ve 25 sn yokluğu kaldırdı**.
- Gönderilen 24 çerçevenin 24'ü kabul edildi.
- Önemli ayrıntı: istasyon bağlamı yalnızca kendine gelen çerçeveleri alır. AWDL çerçevelerini (yönetim çerçeveleri) duymak için kanala giderken MAC bağlamının süzgecine "tüm yönetim çerçeveleri" bayrağı (0x2) eklenip dönünce kaldırılıyor. İlk turda bu yoktu ve 6. kanalda 0 çerçeve duyuldu; bağlantı yine de yaşadı.

Bu, planın en riskli sorusunu yanıtlıyor: tek kartla hem normal Wi-Fi bağlantısı hem AWDL dinleme mümkün; internet yalnızca AirDrop'taki kısa kanal ziyaretlerinde duraklar, kopmaz.


## Köprü sonucu (2026-12-02 akşam): BAŞARILI, ilk denemede (W4)
`probe.ps1 -Bridge`: kart Windows'un sürücüsü olmadan açık ağa katıldı, hız ayarı (TLC) yapıldı, bir Wintun sanal kartı (AXDrop) açıldı ve Windows'a DHCP'den gelen adres, varsayılan yol ve DNS verildi. Windows'tan:
- `ping 1.1.1.1`: 4/4 cevap, ortalama 35 ms.
- DNS çözümleme çalıştı; `https://example.com` 200 döndü (205 ms).
- 8 MB indirme: 7812 KB, 6,4 sn, **10 Mbit/s**. Hız firmware'in seçtiği eski tip (HT olmayan) hızlarla; HT/VHT ve toplulaştırma gelince artacak.
- Köprü 9267 paketi Windows'tan ağa, 10604 paketi ağdan Windows'a taşıdı; IPv6 paketleri atıldı (şimdilik yalnız IPv4), 12 paket komşu adresi çözülemediği için atıldı.
- Temizlik: sanal kart, Wintun sürücüsü ve geçici sertifika kaldırıldı, Wi-Fi geri geldi.
Yani Windows, kartın üstünde bizim yazdığımız Wi-Fi istemcisiyle internete çıkabiliyor. Eksikler: WPA2/WPA3 (şifreli ağlar), DHCP kira yenileme, bağlantı koparsa yeniden bağlanma, IPv6, hız, güç tasarrufu.

## Birleşik mod sonucu (2026-12-11): AirDrop + internet aynı kartta, ilk tam aktarım
`probe.ps1 -Together`, açık 2,4 GHz ağ. Kart Windows'un sürücüsü olmadan ağa istasyon olarak katıldı (adresi AWDL programının seçtiği adres), Windows interneti Wintun üstünden kullandı, sonra "AirDrop kanalı"na geçip AirDrop alıcısı çalıştı.
- **İkinci deneme:** iPhone bilgisayarı buldu, `/Ask` kabul edildi, 2.519.552 baytlık fotoğraf eksiksiz kaydedildi (yaklaşık 4 sn); önce ve sonra HTTPS 200, dönüşten sonra ping 3/3; temizlik tamam. **Bu denemede ağın erişim noktası zaten 6. kanaldaydı**, yani kart kanal değiştirmedi.
- **İlk deneme (erişim noktası 11. kanalda):** kanal 6'ya geçiş, keşif, teklif ve yüklemenin başlaması çalıştı; betik klasörde yarım dosyayı görünce kartı 4 sn sonra eve döndürdüğü için aktarım yarıda kesildi (düzeltildi: alıcının `upload ...: stored` satırı bekleniyor). Eve dönüşte internet yine çalıştı.
- Açık: kanal değiştirerek **tam** aktarım henüz kanıtlanmadı. Erişim noktası 6. kanaldayken internet duraklatmaya gerek yok (iyileştirme). awdld `SET_CHANNEL` istiyor (eşlerin dizisi ağırlıkla 44/149); desteklenirse hız artabilir. 5 GHz ağda bağlantı hâlâ kurulamıyor (erişim noktası ~2 sn sonra atıyor).

## Kanal değiştirmeli tam aktarım (2026-12-11): BAŞARILI
`probe.ps1 -Together -OnChannel 11`: kart 11. kanaldaki erişim noktasına katıldı, AirDrop için 6. kanala geçti, 1.777.751 baytlık fotoğraf eksiksiz kaydedildi (yaklaşık 3 sn), 11. kanala döndü; dönüşten sonra ping 3/3 ve HTTPS 200; temizlik tamam. Böylece tek Wi-Fi kartıyla, Windows'un sürücüsü olmadan, hem internet bağlantısı hem AirDrop çalışıyor; internet yalnızca aktarım sırasında (bu denemede yaklaşık 15 sn) duraklıyor.
Eksik: bu koşuda aktarımdan **önceki** internet sınaması başarısız oldu ("General failure"; sanal kart hazır olur olmaz denendi, Windows henüz kullanmaya başlamamış olabilir, neden doğrulanmadı). Önceki iki koşuda da ilk iki ping böyleydi.

## Önerilen aşamalar (her biri bağımsız bir karar noktası)
0. Hazırlık: bu PC'de Kernel DMA Protection / Secure Boot / "Lock pages in memory" durumu.
1. Register proxy: AX201'in register'ını okumak (kimlik/hardware revision).
2. Firmware'i DMA ile yükleyip "ALIVE" cevabını almak. **En büyük risk noktası; burada başarısız olursa dururuz.**
3. Monitor modda kare alma.
4. Kare gönderme + ACK.
5. winawdl'nin AWDL/AirDrop katmanını bağlamak (lisans notu: GPL parçalar).
6. GitHub'da paylaşım.


## 14 Aralık 2026: kartı yalnız aktarımda ödünç alma (`hwtest.ps1 -Borrow`)

Gerçek kartta ilk deneme başarılı: Windows ağdayken iPhone AirDrop ekranını açtı (Bluetooth, -43 dBm), kart alındı, 2,1 MB fotoğraf alındı, kart geri verildi, Wi-Fi kendiliğinden bağlandı.

| Adım | Süre |
| --- | --- |
| iPhone duyuldu → AirDrop alıcısı hazır | 4,7 sn |
| hazır → aktarım başladı | 25,9 sn |
| aktarım | 7,2 sn |
| fotoğraf alındı → internet geri (`restore.ps1` + yeniden bağlanma) | yaklaşık 35 sn |
| **internetin kesik kaldığı toplam süre** | **73 sn** |

Kısaltılabilecekler (ölçülmedi): telefon mDNS sorusunu hazır olduktan 1 sn sonra gönderdi ama `/Discover` bağlantısını 24 sn sonra açtı; neden bakılmalı. Geri vermede sürücü paketini silmek yerine uygulamanın `GiveBack` yolu kullanılmalı.

## 14 Aralık akşamı: kurulu program ile iki fotoğraf

| Adım | 1. aktarım | 2. aktarım |
|---|---|---|
| Telefon duyuldu -> kart hazır | 3,9 sn | 3,0 sn |
| Kart hazır -> dosya kaydedildi (seçme dahil) | 32 sn | 16 sn |
| Kart geri veriliyor -> internet geldi | ~13 sn | ~11 sn |
| İnternet kesintisi (toplam) | ~50 sn | ~31 sn |

Dosyalar 3,0 ve 4,2 MB. Bilgisayarın telefonda görünmesi kullanıcıya göre ~7 sn.
Kayıtlı ağlar: yalnız dosyaları kopyalamak yetmedi (Windows hiçbirini
listelemedi); dosyalar + `WlanSvc\Interfaces` kayıtları ile 29'u da geldi.

## 14 Aralık gece: artık temizliği ve hızlanma (telefonsuz geçişler)

Geçiş "gönder" isteğiyle başlatıldı, hazır olunca 3 sn sonra bitirildi.

| Adım | Önceki kurulum (yurt, 5 GHz) | `fwboot --stay` (hotspot), 2 geçiş |
|---|---|---|
| Kart alındı | 2,4 sn | 2,7 / 1,9 sn |
| Kart geri verildi, ağa katılma istendi | 7,5 sn | 5,6 / 5,0 sn |
| Sonraki aktarıma hazır | ~3 dk | hemen |
| İnternet kesintisi | ~33 sn (ping; güvenilir değil) | ~17 / ~20 sn (TCP) |

Bulunanlar: her geçiş 2 gizli Wi-Fi Direct aygıtı ve eski bağdaştırıcı kayıtları
bırakıyordu (ilk temizlikte 85 aygıt, 127 kayıt; sonra geçiş başına 1-2 + 2-3).
Radyo programı her geçişte yeniden başladığı için 2 MB blok yeniden aranıyor, 90
sn'lik bekleme yetmiyordu. `link.json` yazılırken okununca "kapalı" sayılıyordu.
