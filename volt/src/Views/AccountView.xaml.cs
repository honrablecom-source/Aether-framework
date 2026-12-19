using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media.Effects;
using System.Windows.Threading;
using volt.Core;

namespace volt.Views
{
    public partial class AccountView : UserControl
    {
        public event Action? BackRequested;
        readonly DispatcherTimer _timer = new() { Interval = TimeSpan.FromSeconds(1) };
        bool _revealEmail;

        public AccountView()
        {
            InitializeComponent();
            AccountService.Changed += () => Dispatcher.Invoke(Refresh);
            _timer.Tick += (_, _) => UpdateHwid();
            IsVisibleChanged += (_, _) =>
            {
                if (IsVisible) { _revealEmail = false; Refresh(); _timer.Start(); }
                else _timer.Stop();
            };
        }

        void Back_Click(object sender, RoutedEventArgs e) => BackRequested?.Invoke();

        public void Refresh()
        {
            var d = AccountService.Data;
            UserName.Text = d.Username;
            AvatarText.Text = string.IsNullOrEmpty(d.Username) ? "?" : d.Username[..1].ToUpperInvariant();
            UserEmail.Text = string.IsNullOrEmpty(d.Email) ? "no email on file" : d.Email;
            UserEmail.Effect = App.Settings.PrivacyMode && !_revealEmail ? new BlurEffect { Radius = 7 } : null;
            UserEmail.ToolTip = App.Settings.PrivacyMode ? (_revealEmail ? "Click to hide" : "Click to reveal") : null;
            RoleText.Text = d.Role;
            MemberSince.Text = $"Member since {d.MemberSince:MMM d, yyyy}";

            bool active = AccountService.IsActive;
            StatusBadgeText.Text = active ? "Active" : "Inactive";
            var ends = AccountService.Ends;
            if (ends is { } e && active)
            {
                var days = (int)Math.Floor((e - DateTime.Now).TotalDays);
                RemainingText.Text = days == 1 ? "1 day" : $"{days} days";
            }
            else RemainingText.Text = "0 days";
            StartedText.Text = AccountService.Started is { } s ? s.ToString("M/d/yyyy") : "—";
            EndsText.Text = ends is { } en ? en.ToString("M/d/yyyy") : "—";

            KeyList.Children.Clear();
            foreach (var k in d.Keys.OrderByDescending(k => k.Claimed))
                KeyList.Children.Add(KeyRow(k));
            KeyCount.Text = d.Keys.Count.ToString();
            NoKeys.Visibility = d.Keys.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
            UpdateHwid();
        }

        FrameworkElement KeyRow(LicenseKey k)
        {
            var g = new Grid { Margin = new Thickness(13, 6, 13, 6) };
            var sp = new StackPanel();
            var key = new TextBlock { Text = k.Key, FontFamily = (System.Windows.Media.FontFamily)FindResource("MonoFont"), FontSize = 10.5 };
            key.SetResourceReference(TextBlock.ForegroundProperty, "Text.Primary");
            var meta = new TextBlock { Text = $"Claimed {k.Claimed:M/d/yyyy}  Expires {k.Expires:M/d/yyyy}", FontSize = 11, Margin = new Thickness(0, 4, 0, 0) };
            meta.SetResourceReference(TextBlock.ForegroundProperty, "Text.Secondary");
            sp.Children.Add(key);
            sp.Children.Add(meta);
            g.Children.Add(sp);
            var badgeText = new TextBlock { Text = k.Plan, FontSize = 11.5, FontWeight = FontWeights.SemiBold };
            badgeText.SetResourceReference(TextBlock.ForegroundProperty, "Text.Bright");
            var badge = new Border { Child = badgeText, Height = 20, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Top };
            badge.SetResourceReference(StyleProperty, "Badge");
            badge.HorizontalAlignment = HorizontalAlignment.Right;
            g.Children.Add(badge);
            return g;
        }

        void UpdateHwid()
        {
            var cooldown = AccountService.HwidOnCooldown;
            var at = AccountService.HwidAvailableAt;
            HwidButton.IsEnabled = !cooldown;
            HwidButtonText.Text = cooldown ? "On Cooldown" : "Reset HWID";
            if (cooldown)
            {
                var left = at - DateTime.Now;
                HwidText.Text = $"Available {at:M/d/yyyy, h:mm:ss tt} ({(int)left.TotalHours}h {left.Minutes}m)";
                var elapsed = 1 - left.TotalSeconds / AccountService.HwidCooldown.TotalSeconds;
                var parent = (FrameworkElement)HwidProgress.Parent;
                HwidProgress.Width = Math.Max(0, parent.ActualWidth * Math.Clamp(elapsed, 0, 1));
            }
            else
            {
                HwidText.Text = "Available now";
                HwidProgress.Width = ((FrameworkElement)HwidProgress.Parent).ActualWidth;
            }
        }

        void Email_Click(object sender, MouseButtonEventArgs e)
        {
            if (!App.Settings.PrivacyMode) return;
            _revealEmail = !_revealEmail;
            Refresh();
        }

        void KeyInput_TextChanged(object sender, TextChangedEventArgs e)
        {
            ClaimButton.IsEnabled = KeyInput.Text.Trim().Length > 0;
            ClaimMessage.Visibility = Visibility.Collapsed;
        }

        void KeyInput_KeyDown(object sender, KeyEventArgs e)
        {
            if (e.Key == Key.Enter && ClaimButton.IsEnabled) Claim_Click(sender, e);
        }

        async void Claim_Click(object sender, RoutedEventArgs e)
        {
            ClaimButton.IsEnabled = false;
            var (ok, message) = await AccountService.ClaimAsync(KeyInput.Text);
            ClaimMessage.Text = message;
            ClaimMessage.Visibility = Visibility.Visible;
            ClaimMessage.SetResourceReference(TextBlock.ForegroundProperty, ok ? "Success" : "Danger");
            if (ok) KeyInput.Text = "";
            ClaimButton.IsEnabled = KeyInput.Text.Trim().Length > 0;
        }

        void Hwid_Click(object sender, RoutedEventArgs e)
        {
            if (MessageBox.Show(Window.GetWindow(this), "Reset your hardware ID? You can do this once every 24 hours.", "Hardware ID reset",
                    MessageBoxButton.YesNo, MessageBoxImage.Question) == MessageBoxResult.Yes)
                AccountService.ResetHwid();
        }

        void SignOut_Click(object sender, RoutedEventArgs e)
        {
            if (MessageBox.Show(Window.GetWindow(this), "Sign out of this device?", "Sign out",
                    MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes) return;
            AccountService.SignOut();
            BackRequested?.Invoke();
        }
    }
}
