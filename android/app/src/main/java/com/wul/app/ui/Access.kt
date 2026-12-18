package com.wul.app.ui

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.wul.app.MainViewModel

/**
 * Окна доступа, общие для обеих тем: ввод токена (модуль ответил 401) и показ токена/пароля OTA.
 * Цвета передаёт тема, чтобы окна выглядели «своими».
 */
@Composable
fun AccessDialogs(vm: MainViewModel, bg: Color, fg: Color, muted: Color, accent: Color) {
  val need by vm.needToken.collectAsStateWithLifecycle()
  val secrets by vm.secrets.collectAsStateWithLifecycle()
  val clip = LocalClipboardManager.current

  if (need) {
    var v by remember { mutableStateOf("") }
    AlertDialog(
      onDismissRequest = { vm.dismissTokenAsk() },
      title = { Text(tr("Нужен токен доступа", "Access token required")) },
      text = {
        Column {
          Text(tr("Модуль просит токен. Его показывает панель часов (раздел «Доступ и копия») или экран «Доступ» в приложении, " +
            "либо он лежит в файле .secrets/wul.env.",
            "The module asks for a token. It is shown in the clock panel (“Access & backup”) or on the app's Access screen."))
          Spacer(Modifier.height(10.dp))
          OutlinedTextField(v, { v = it }, singleLine = true, label = { Text("Token") })
        }
      },
      confirmButton = { TextButton(onClick = { vm.setToken(v) }, enabled = v.isNotBlank()) { Text(tr("Войти", "Sign in"), color = accent) } },
      dismissButton = { TextButton(onClick = { vm.dismissTokenAsk() }) { Text(tr("Позже", "Later"), color = fg) } },
      containerColor = bg, titleContentColor = fg, textContentColor = muted,
    )
  }

  secrets?.let { sc ->
    AlertDialog(
      onDismissRequest = { vm.closeSecrets() },
      title = { Text(tr("Доступ к модулю", "Module access")) },
      text = {
        SelectionContainer {
          Column {
            Text(tr("Токен (приложение, панель, скрипты):", "Token (app, panel, scripts):"))
            Text(sc.token.ifBlank { "—" }, color = fg, fontFamily = FontFamily.Monospace)
            Spacer(Modifier.height(10.dp))
            Text(tr("Пароль прошивки по Wi-Fi (OTA):", "Wi-Fi firmware update (OTA) password:"))
            Text(sc.ota.ifBlank { "—" }, color = fg, fontFamily = FontFamily.Monospace)
            Spacer(Modifier.height(10.dp))
            Text(if (sc.auth) tr("Защита включена: без токена модуль не отвечает.", "Protection is on: the module needs the token for everything.")
              else tr("Защита выключена: токен нужен только для опасных команд (сырые кадры, сброс, пароли, загрузка файлов).",
                "Protection is off: the token is needed only for risky commands (raw frames, reset, passwords, uploads)."))
          }
        }
      },
      confirmButton = { TextButton(onClick = { vm.closeSecrets() }) { Text("OK", color = accent) } },
      dismissButton = {
        TextButton(onClick = { clip.setText(AnnotatedString("token: ${sc.token}\nota: ${sc.ota}")) }) { Text(tr("Скопировать", "Copy"), color = fg) }
      },
      containerColor = bg, titleContentColor = fg, textContentColor = muted,
    )
  }
}
