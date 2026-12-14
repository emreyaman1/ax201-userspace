using Axdrop.Model;

namespace Axdrop.Views;

/// <summary>The words the window's pictures are made of, for XAML (x:Static).</summary>
public static class Texts
{
    public static string Settings => L.T("Settings", "Ayarlar");
    public static string Decline => L.T("Decline", "Reddet");
    public static string Accept => L.T("Accept", "Kabul et");
    public static string Dismiss => L.T("Dismiss", "Kapat");
    public static string OpenLogs => L.T("Open the logs", "Kayıtları aç");
    public static string Nearby => L.T("Nearby", "Yakında");
    public static string Send => L.T("Send", "Gönder");
    public static string StopSending => L.T("Stop sending", "Göndermeyi durdur");
    public static string OpenFolder => L.T("Open folder", "Klasörü aç");
    public static string Received => L.T("Received", "Alınanlar");
    public static string Open => L.T("Open", "Aç");
    public static string PlayVideo => L.T("Play the video", "Videoyu oynat");
    public static string ShowInFolder => L.T("Show in folder", "Klasörde göster");
    public static string DropToSend => L.T("Drop files here to send them", "Göndermek için dosyaları buraya bırakın");
    public static string ChooseFiles => L.T("Choose files", "Dosya seç");
    public static string PasteHint => L.T("Ctrl+V pastes files copied in Explorer", "Gezgin'de kopyalanan dosyalar Ctrl+V ile eklenir");
    public static string Remove => L.T("Remove", "Çıkar");
    public static string Add => L.T("Add", "Ekle");
    public static string AddFiles => L.T("Add files", "Dosya ekle");
    public static string Clear => L.T("Clear", "Temizle");
    public static string ClearFiles => L.T("Clear the files", "Dosyaları temizle");
    public static string CloseEsc => L.T("Close (Esc)", "Kapat (Esc)");
    public static string CloseSettings => L.T("Close settings", "Ayarları kapat");
    public static string NameOthersSee => L.T("Name other devices see", "Diğer cihazların gördüğü ad");
    public static string ReceivedGoTo => L.T("Received files go to", "Gelen dosyalar şuraya kaydedilir");
    public static string ChangeFolder => L.T("Change folder", "Klasörü değiştir");
    public static string WhenWantsToSend => L.T("When a device wants to send files", "Bir cihaz dosya göndermek istediğinde");
    public static string AskFirst => L.T("Ask me first", "Önce bana sor");
    public static string TakeEverything => L.T("Take everything", "Gelen her şeyi al");
    public static string TakeEverythingWarning =>
        L.T("Anyone in range can then put files in that folder.", "Menzildeki herkes o klasöre dosya koyabilir.");
    public static string AlwaysAccepted => L.T("Always accepted", "Hep kabul edilenler");
    public static string StopAlwaysAccepting => L.T("Stop always accepting", "Artık hep kabul etme");
    public static string KnownByName =>
        L.T("A device is known by the name and model it gives. Another device giving the same would be accepted too.",
            "Cihaz, söylediği ad ve modelle tanınır. Aynısını söyleyen başka bir cihaz da kabul edilir.");
    public static string ShowRequests => L.T("Show requests and arrivals on screen", "İstekleri ve gelenleri ekranda göster");
    public static string ShowRequestsHint =>
        L.T("As cards in the corner, while axdrop is not the window in front.", "axdrop öndeki pencere değilken köşede kart olarak.");
    public static string KeepReceiving => L.T("Keep receiving when the window is closed", "Pencere kapanınca almaya devam et");
    public static string KeepReceivingHint =>
        L.T("axdrop stays in the notification area. Quit it from its icon there.",
            "axdrop bildirim alanında kalır. Oradaki simgesinden kapatılır.");
    public static string StartWithWindows => L.T("Start with Windows", "Windows açılınca başlat");
    public static string StartWithWindowsHint =>
        L.T("AirDrop is ready after you sign in, with nothing to open.", "Oturum açınca AirDrop kendiliğinden hazır olur.");
    public static string OpenArrivals => L.T("Open photos and videos as they arrive", "Gelen fotoğraf ve videoyu hemen aç");
    public static string ProjectPage => L.T("Project page", "Proje sayfası");
    public static string OpenApp => L.T("Open axdrop", "axdrop'u aç");
    public static string Quit => L.T("Quit", "Çıkış");
}
