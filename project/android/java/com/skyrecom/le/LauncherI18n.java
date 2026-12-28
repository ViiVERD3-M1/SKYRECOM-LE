package com.skyrecom.le;

import android.content.Context;
import android.content.SharedPreferences;

import java.util.HashMap;
import java.util.Map;

/**
 * SKYRECOM LE — Complete Launcher Localization Engine (PT_BR / EN_US / ES_ES / RU_RU).
 * Translates all launcher screens, tabs, sub-tabs, option titles/subtitles,
 * spinners, dialogs, toasts, Control Customizer, In-Game Drawer, FOMOD Wizard,
 * Info/License/Legal modal, and Touch Map labels.
 */
public final class LauncherI18n {
    public static final String PREFS = "skyrecom_launcher";
    public static final String KEY_LANG = "launcher_lang";

    public static final String PT_BR = "PT_BR";
    public static final String EN_US = "EN_US";
    public static final String ES_ES = "ES_ES";
    public static final String RU_RU = "RU_RU";
    public static final String[] CODES = { PT_BR, EN_US, ES_ES, RU_RU };
    public static final String[] DISPLAY_NAMES = {
        "PT_BR — Português",
        "EN_US — English",
        "ES_ES — Español",
        "RU_RU — Русский"
    };

    private static final Map<String, String> EN = new HashMap<>();
    private static final Map<String, String> ES = new HashMap<>();
    private static final Map<String, String> RU = new HashMap<>();
    private static final Map<String, String> EN_CI = new HashMap<>();
    private static final Map<String, String> ES_CI = new HashMap<>();
    private static final Map<String, String> RU_CI = new HashMap<>();

    static {
        /* ==================== HOME SCREEN ==================== */
        add("JOGAR", "PLAY", "JUGAR", "ИГРАТЬ");
        add("LOAD", "LOAD", "CARGAR", "ЗАГРУЗИТЬ");
        add("OPÇÕES", "OPTIONS", "OPCIONES", "НАСТРОЙКИ");
        add("MODS", "MODS", "MODS", "МОДЫ");
        add("Pronto", "Ready", "Listo", "Готово");
        add("Selecione a pasta do Skyrim LE em Opções", "Select Skyrim LE folder in Options", "Selecciona la carpeta de Skyrim LE en Opciones", "Выберите папку Skyrim LE в Настройках");
        add("Instalação pendente", "Setup pending", "Instalación pendiente", "Требуется настройка");
        add("Idioma do Launcher", "Launcher Language", "Idioma del Launcher", "Язык лаунчера");

        /* ==================== FOOTER & COMMON ACTIONS ==================== */
        add("PADRÃO", "DEFAULTS", "DEFECTO", "СБРОС");
        add("SALVAR", "SAVE", "GUARDAR", "СОХРАНИТЬ");
        add("VOLTAR", "BACK", "VOLVER", "НАЗАД");
        add("FECHAR", "CLOSE", "CERRAR", "ЗАКРЫТЬ");
        add("CANCELAR", "CANCEL", "CANCELAR", "ОТМЕНА");
        add("APLICAR", "APPLY", "APLICAR", "ПРИМЕНИТЬ");
        add("CONFIRMAR", "CONFIRM", "CONFIRMAR", "ПОДТВЕРДИТЬ");
        add("EXCLUIR", "DELETE", "ELIMINAR", "УДАЛИТЬ");
        add("SELECIONAR", "SELECT", "SELECCIONAR", "ВЫБРАТЬ");
        add("Sim", "Yes", "Sí", "Да");
        add("Não", "No", "No", "Нет");
        add("Anterior", "Previous", "Anterior", "Назад");
        add("Próximo", "Next", "Siguiente", "Далее");
        add("Próximo ▶", "Next ▶", "Siguiente ▶", "Далее ▶");
        add("Próximo  ▶", "Next  ▶", "Siguiente  ▶", "Далее  ▶");
        add("◀ Voltar", "◀ Back", "◀ Volver", "◀ Назад");
        add("Avançar ▶", "Next ▶", "Siguiente ▶", "Далее ▶");
        add("Concluir", "Finish", "Finalizar", "Готово");
        add("Pular", "Skip", "Omitir", "Пропустить");
        add("Fechar", "Close", "Cerrar", "Закрыть");
        add("Confirmar", "Confirm", "Confirmar", "Подтвердить");
        add("Limpar", "Clear", "Limpiar", "Очистить");
        add("Limpar Todos", "Clear All", "Limpiar Todos", "Очистить все");
        add("Carregar", "Load", "Cargar", "Загрузить");
        add("Ativar", "Enable", "Activar", "Включить");
        add("Desativar", "Disable", "Desactivar", "Отключить");
        add("Subir", "Up", "Subir", "Вверх");
        add("Descer", "Down", "Bajar", "Вниз");
        add("Excluir", "Delete", "Eliminar", "Удалить");
        add("Instalar", "Install", "Instalar", "Установить");
        add("Instalar ✓", "Install ✓", "Instalar ✓", "Установить ✓");
        add("Remover", "Remove", "Eliminar", "Удалить");
        add("Substituir", "Replace", "Reemplazar", "Заменить");
        add("Substituir Todos", "Replace All", "Reemplazar Todos", "Заменить все");
        add("Manter Atual", "Keep Current", "Mantener Actual", "Оставить текущий");
        add("Manter Todos", "Keep All", "Mantener Todos", "Оставить все");
        add("Cancelar Instalação", "Cancel Installation", "Cancelar Instalación", "Отменить установку");
        add("Sel. Todos", "Sel. All", "Sel. Todos", "Выбрать все");
        add("Desativar (0)", "Disable (0)", "Desactivar (0)", "Отключить (0)");
        add("Ativar", "Enable", "Activar", "Включить");
        add("Ativar (0)", "Enable (0)", "Activar (0)", "Включить (0)");
        add("Instalar SKSE", "Install SKSE", "Instalar SKSE", "Установить SKSE");
        add("Instalar SKSE 1.7.3 Oficial", "Install Official SKSE 1.7.3", "Instalar SKSE 1.7.3 Oficial", "Установка официального SKSE 1.7.3");
        add("Selecione o pacote oficial do SKSE 1.7.3 (.7z, .zip ou .rar) baixado da Silverlock (ou skse_1_9_32.dll).\n\nO instalador varre todas as subpastas, instala cada arquivo no local correto da pasta do jogo e autentica a integridade arquivo por arquivo.",
            "Select the official SKSE 1.7.3 package (.7z, .zip or .rar) downloaded from Silverlock (or skse_1_9_32.dll).\n\nThe installer scans all subfolders, places each file in its proper game directory, and verifies integrity file by file.",
            "Selecciona el paquete oficial de SKSE 1.7.3 (.7z, .zip o .rar) descargado de Silverlock (o skse_1_9_32.dll).\n\nEl instalador analiza todas las subcarpetas, instala cada archivo en su ubicación correcta y verifica la integridad archivo por archivo.",
            "Выберите официальный архив SKSE 1.7.3 (.7z, .zip или .rar), скачанный с Silverlock (или skse_1_9_32.dll).\n\nУстановщик проверит все подпапки, разместит каждый файл в нужной папке игры и проверит целостность каждого файла.");
        add("Selecionar Arquivo", "Select File", "Seleccionar Archivo", "Выбрать файл");
        add("Lista de mods e plugins atualizada.", "Mod and plugin list refreshed.", "Lista de mods y plugins actualizada.", "Список модов и плагинов обновлён.");
        add("Pesquisar mods...", "Search mods...", "Buscar mods...", "Поиск модов...");
        add("Nenhum mod encontrado para a pesquisa.", "No mods match your search.", "No se encontraron mods para la búsqueda.", "Моды по запросу не найдены.");
        add("Os mods selecionados já estavam ativados.", "Selected mods were already enabled.", "Los mods seleccionados ya estaban activados.", "Выбранные моды уже были включены.");
        add("Instalando Mod", "Installing Mod", "Instalando Mod", "Установка мода");
        add("Instalando SKSE 1.7.3", "Installing SKSE 1.7.3", "Instalando SKSE 1.7.3", "Установка SKSE 1.7.3");
        add("Verificando e aplicando arquivos em Data/...", "Verifying and deploying files to Data/...", "Verificando y aplicando archivos en Data/...", "Проверка и применение файлов в Data/...");
        add("SKSE 1.7.3 instalado e verificado!", "SKSE 1.7.3 installed and verified!", "¡SKSE 1.7.3 instalado y verificado!", "SKSE 1.7.3 установлен и проверен!");
        add("Falha ao Instalar SKSE", "Failed to Install SKSE", "Error al Instalar SKSE", "Ошибка установки SKSE");
        add("Excluir (0)", "Delete (0)", "Eliminar (0)", "Удалить (0)");

        /* ==================== OPTIONS TABS & SUB-TABS ==================== */
        add("GRÁFICOS/DESEMPENHO", "GRAPHICS/PERFORMANCE", "GRÁFICOS/RENDIMIENTO", "ГРАФИКА/ПРОИЗВОД.");
        add("CONTROLES", "CONTROLS", "CONTROLES", "УПРАВЛЕНИЕ");
        add("NA TELA", "ON SCREEN", "EN PANTALLA", "НА ЭКРАНЕ");
        add("Na Tela", "On Screen", "En Pantalla", "На экране");
        add("GERAL", "GENERAL", "GENERAL", "ОБЩИЕ");
        add("GRÁFICOS", "GRAPHICS", "GRÁFICOS", "ГРАФИКА");
        add("IMAGEM", "IMAGE", "IMAGEN", "ИЗОБРАЖЕНИЕ");
        add("DESEMPENHO", "PERFORMANCE", "RENDIMIENTO", "ПРОИЗВОДИТЕЛЬНОСТЬ");
        add("Métricas", "Metrics", "Métricas", "Метрики");

        /* ==================== GRAPHICS SUB-TAB ==================== */
        add("Resolução/Aspecto", "Resolution/Aspect", "Resolución/Aspecto", "Разрешение / Формат");
        add("Proporção de tela e resolução interna D3D9/MALVYR 9", "Screen aspect ratio and internal D3D9/MALVYR 9 resolution", "Relación de aspecto y resolución interna D3D9/MALVYR 9", "Соотношение сторон и внутреннее разрешение D3D9/MALVYR 9");
        add("Proporção da tela e resolução interna D3D9/MALVYR 9", "Screen aspect ratio and internal D3D9/MALVYR 9 resolution", "Relación de aspecto y resolución interna D3D9/MALVYR 9", "Соотношение сторон и внутреннее разрешение D3D9/MALVYR 9");
        add("Proporção de tela e resolução interna (MALVYR 9)", "Screen aspect ratio and internal resolution (MALVYR 9)", "Relación de aspecto y resolución interna (MALVYR 9)", "Соотношение сторон и внутреннее разрешение (MALVYR 9)");
        add("Inicializando motor & MALVYR 9...", "Initializing engine & MALVYR 9...", "Inicializando motor & MALVYR 9...", "Инициализация движка и MALVYR 9...");
        add("Nativa", "Native", "Nativa", "Родное");
        add("Esticar para tela", "Stretch to screen", "Estirar a pantalla", "Растянуть на экран");
        add("Preenche toda a tela sem barras pretas (desmarcado preserva a proporção exata)",
            "Fills the entire screen without black bars (unchecked preserves exact aspect ratio)",
            "Llena toda la pantalla sin barras negras (desmarcado preserva la proporción exacta)",
            "Заполняет весь экран без чёрных полос (если снято — сохраняет точные пропорции)");
        add("Preenche toda a tela sem barras pretas (desmarcado preserva a proporção exata). Aviso: pode causar bugs visuais com alguns mods.",
            "Fills the entire screen without black bars (unchecked preserves exact aspect ratio). Warning: may cause visual bugs with some mods.",
            "Llena toda la pantalla sin barras negras (desmarcado preserva la proporción exacta). Aviso: puede causar errores visuales con algunos mods.",
            "Заполняет весь экран без чёрных полос (если снято — сохраняет точные пропорции). Внимание: может вызывать визуальные баги с некоторыми модами.");
        add("Dimensões Personalizadas", "Custom Dimensions", "Dimensiones Personalizadas", "Пользовательское разрешение");
        add("Largura × Altura (valores pares)", "Width × Height (even values)", "Ancho × Alto (valores pares)", "Ширина × Высота (чётные значения)");
        add("Custom: ", "Custom: ", "Personalizado: ", "Своё: ");
        add("Preset Gráfico", "Graphics Preset", "Preajuste Gráfico", "Пресет графики");
        add("Aplica os valores oficiais do Skyrim LE (Detalhes + Distância)", "Applies official Skyrim LE values (Detail + Distance)", "Aplica los valores oficiales de Skyrim LE (Detalle + Distancia)", "Применяет официальные настройки Skyrim LE (Детали + Дальность)");
        add("Baixa", "Low", "Baja", "Низкое");
        add("Média", "Medium", "Media", "Среднее");
        add("Alta", "High", "Alta", "Высокое");
        add("Ultra", "Ultra", "Ultra", "Ультра");
        add("Baixo", "Low", "Bajo", "Низкий");
        add("Médio", "Medium", "Medio", "Средний");
        add("Alto", "High", "Alto", "Высокий");
        add("Baixo–Médio", "Low–Medium", "Bajo–Medio", "Низко-средний");
        add("Muito Baixo", "Very Low", "Muy Bajo", "Очень низкий");
        add("Sobrevivência", "Survival", "Supervivencia", "Минимальный");
        add("Nenhum", "None", "Ninguno", "Нет");
        add("Desligado", "Off", "Desactivado", "Выкл.");
        add("Desligada", "Off", "Desactivada", "Выкл.");
        add("Personalizada", "Custom", "Personalizada", "Пользовательское");
        add("Qualidade das Texturas", "Texture Quality", "Calidad de Texturas", "Качество текстур");
        add("Nível de detalhe das texturas (SkyrimPrefs.ini)", "Texture detail level (SkyrimPrefs.ini)", "Nivel de detalle de texturas (SkyrimPrefs.ini)", "Уровень детализации текстур (SkyrimPrefs.ini)");
        add("Filtro Anisotrópico", "Anisotropic Filtering", "Filtrado Anisotrópico", "Анизотропная фильтрация");
        add("Nitidez de texturas em ângulo oblíquo", "Texture sharpness at oblique angles", "Nitidez de texturas en ángulo oblicuo", "Чёткость текстур под острым углом");
        add("Anti-Aliasing", "Anti-Aliasing", "Antialiasing", "Сглаживание");
        add("Suavização de serrilhado (escolha apenas uma opção por vez)", "Edge smoothing (choose only one option at a time)", "Suavizado de bordes (elige solo una opción a la vez)", "Сглаживание краёв (выберите только один вариант)");
        add("Suavização de serrilhado (escolha apenas um: FXAA nativo ou SMAA aprimorado e leve)",
            "Edge smoothing (choose only one: native FXAA or enhanced lightweight SMAA)",
            "Suavizado de bordes (elige solo uno: FXAA nativo o SMAA mejorado y ligero)",
            "Сглаживание краёв (выберите одно: нативный FXAA или лёгкий улучшенный SMAA)");
        add("Escolha apenas um modo por vez: FXAA (nativo) ou SMAA (nitidez superior e leve no blit Vulkan).",
            "Choose only one mode at a time: FXAA (native) or SMAA (sharper, lightweight Vulkan blit).",
            "Elige solo un modo a la vez: FXAA (nativo) o SMAA (más nítido y ligero en blit Vulkan).",
            "Выберите один режим: FXAA (нативный) или SMAA (чётче и легче в Vulkan blit).");
        add("Suavização de serrilhado (escolha apenas um: FXAA nativo ou SMAA Baixo/Médio)",
            "Edge smoothing (choose only one: native FXAA or SMAA Low/Medium)",
            "Suavizado de bordes (elige solo uno: FXAA nativo o SMAA Bajo/Medio)",
            "Сглаживание краёв (выберите одно: нативный FXAA или SMAA Низкий/Средний)");
        add("Escolha apenas um modo por vez: FXAA (nativo), SMAA Baixo (ultraleve) ou SMAA Médio (maior suavização de bordas e diagonais).",
            "Choose only one mode at a time: FXAA (native), SMAA Low (ultra-light), or SMAA Medium (stronger edge and diagonal smoothing).",
            "Elige solo un modo a la vez: FXAA (nativo), SMAA Bajo (ultraligero) o SMAA Medio (mayor suavizado de bordes y diagonales).",
            "Выберите один режим: FXAA (нативный), SMAA Низкий (ультралёгкий) или SMAA Средний (сильное сглаживание краёв и диагоналей).");
        add("SMAA Baixo", "SMAA Low", "SMAA Bajo", "SMAA Низкий");
        add("SMAA Médio", "SMAA Medium", "SMAA Medio", "SMAA Средний");
        add("SMAA (Leve)", "SMAA (Light)", "SMAA (Ligero)", "SMAA (Лёгкий)");
        add("SSAO (Oclusão Ambiental)", "SSAO (Ambient Occlusion)", "SSAO (Oclusión Ambiental)", "SSAO (Затенение окружения)");
        add("Sombreamento de contato em cantos e fendas (SAO nativo D3D9)", "Contact shading in corners and crevices (native D3D9 SAO)", "Sombreado de contacto en esquinas y grietas (SAO nativo D3D9)", "Контактные тени в углах и щелях (нативный D3D9 SAO)");
        add("Detalhe das Sombras", "Shadow Detail", "Detalle de Sombras", "Качество теней");
        add("Resolução e qualidade das sombras (512–4096)", "Shadow resolution and quality (512–4096)", "Resolución y calidad de sombras (512–4096)", "Разрешение и качество теней (512–4096)");
        add("Resolução e qualidade das sombras (Desligado ou 512–4096)", "Shadow resolution and quality (Off or 512–4096)", "Resolución y calidad de sombras (Desactivado o 512–4096)", "Разрешение и качество теней (Выкл. или 512–4096)");
        add("Blur Radial", "Radial Blur", "Desenfoque Radial", "Радиальное размытие");
        add("Qualidade do desfoque radial", "Radial blur quality", "Calidad del desenfoque radial", "Качество радиального размытия");
        add("Quantidade de Decais", "Decal Quantity", "Cantidad de Calcomanías", "Количество декалей");
        add("Marcas de sangue, flechas e impactos", "Blood marks, arrows, and impact decals", "Marcas de sangre, flechas e impactos", "Следы крови, стрел и ударов");
        add("Reflexos na Água: Terreno", "Water Reflections: Land", "Reflejos en Agua: Terreno", "Отражения в воде: Ландшафт");
        add("Reflexos na Água: Árvores", "Water Reflections: Trees", "Reflejos en Agua: Árboles", "Отражения в воде: Деревья");
        add("Reflexos na Água: Objetos", "Water Reflections: Objects", "Reflejos en Agua: Objetos", "Отражения в воде: Объекты");
        add("Reflexos na Água: Céu", "Water Reflections: Sky", "Reflejos en Agua: Cielo", "Отражения в воде: Небо");
        add("Distância: Objetos", "Fade: Objects", "Distancia: Objetos", "Дальность: Объекты");
        add("Distância: NPCs/Atores", "Fade: Actors/NPCs", "Distancia: Actores/NPCs", "Дальность: Персонажи");
        add("Distância: Grama", "Fade: Grass", "Distancia: Hierba", "Дальность: Трава");
        add("Distância: Especular", "Fade: Specularity", "Distancia: Especular", "Дальность: Блики");
        add("Distância: Luzes", "Fade: Lights", "Distancia: Luces", "Дальность: Освещение");
        add("Distância: Itens", "Fade: Items", "Distancia: Objetos/Ítems", "Дальность: Предметы");
        add("Detalhe de Objetos Distantes", "Distant Object Detail", "Detalle de Objetos Distantes", "Детализация дальних объектов");
        add("LOD de terreno e árvores distantes", "Distant terrain and tree LOD", "LOD de terreno y árboles distantes", "LOD ландшафта и дальних деревьев");
        add("Fade de Detalhe de Objetos", "Object Detail Fade", "Desvanecimiento de Detalle", "Сглаживание дальних объектов");
        add("Transição suave de malhas à distância", "Smooth mesh transition at distance", "Transición suave de mallas a distancia", "Плавный переход моделей на расстоянии");
        add("Tamanho das Fontes", "Font Size", "Tamaño de Fuente", "Размер шрифта");
        add("Função experimental", "Experimental feature", "Función experimental", "Экспериментальная функция");
        add("Nível 1 (Grande)", "Level 1 (Large)", "Nivel 1 (Grande)", "Уровень 1 (Крупный)");
        add("Nível 2 (Extra Grande)", "Level 2 (Extra Large)", "Nivel 2 (Extra Grande)", "Уровень 2 (Очень крупный)");
        add("Ultra Wide Fix (Adaptativo)", "Ultra Wide Fix (Adaptive)", "Ultra Wide Fix (Adaptativo)", "Ultra Wide Fix (Адаптивный)");
        add("Adapta menus, HUD e legendas automaticamente em resoluções > 16:9 (21:9 / Nativa) sem cortar bordas",
            "Automatically adapts menus, HUD and subtitles on > 16:9 displays (21:9 / Native) without edge cropping",
            "Adapta menús, HUD y subtítulos automáticamente en resoluciones > 16:9 (21:9 / Nativa) sin recortar bordes",
            "Автоматически адаптирует меню, интерфейс и субтитры на экранах > 16:9 (21:9 / Родное) без обрезки краёв");
        add("Adapta menus, HUD e legendas automaticamente em resoluções > 16:9 (21:9 / Nativa) sem cortar bordas. Aviso: pode causar bugs visuais com alguns mods.",
            "Automatically adapts menus, HUD and subtitles on > 16:9 displays (21:9 / Native) without edge cropping. Warning: may cause visual bugs with some mods.",
            "Adapta menús, HUD y subtítulos automáticamente en resoluciones > 16:9 (21:9 / Nativa) sin recortar bordes. Aviso: puede causar errores visuales con algunos mods.",
            "Автоматически адаптирует меню, интерфейс и субтитры на экранах > 16:9 (21:9 / Родное) без обрезки краёв. Внимание: может вызывать визуальные баги с некоторыми модами.");
        add("Disponível apenas em 21:9, Nativa ou resolução personalizada",
            "Available only in 21:9, Native, or custom resolution",
            "Disponible solo en 21:9, Nativa o resolución personalizada",
            "Доступно только для 21:9, Родного или пользовательского разрешения");
        add("Disponível apenas em 21:9, Nativa ou resolução personalizada. Aviso: pode causar bugs visuais com alguns mods.",
            "Available only in 21:9, Native, or custom resolution. Warning: may cause visual bugs with some mods.",
            "Disponible solo en 21:9, Nativa o resolución personalizada. Aviso: puede causar errores visuales con algunos mods.",
            "Доступно только для 21:9, Родного или пользовательского разрешения. Внимание: может вызывать визуальные баги с некоторыми модами.");

        /* ==================== IMAGE SUB-TAB ==================== */
        add("Boost de Nitidez (Sharpening)", "Sharpening Boost", "Aumento de Nitidez (Sharpening)", "Повышение резкости (Sharpening)");
        add("Afiamento adaptativo zero-pass no shader MALVYR 9 (sem perda de FPS)", "Zero-pass adaptive sharpening in MALVYR 9 shader (zero FPS loss)", "Nitidez adaptativa zero-pass en shader MALVYR 9 (sin pérdida de FPS)", "Адаптивная резкость zero-pass в шейдере MALVYR 9 (без потери FPS)");
        add("Afiamento zero-pass fundido no blit Vulkan (sem perda de FPS)", "Zero-pass sharpening fused in Vulkan blit (zero FPS loss)", "Nitidez zero-pass fusionada en blit Vulkan (sin pérdida de FPS)", "Резкость zero-pass в Vulkan blit (без потери FPS)");
        add("Color Boost (Perfil de Cor)", "Color Boost (Color Profile)", "Color Boost (Perfil de Color)", "Усиление цвета (Цветовой профиль)");
        add("Color Boost (Perfil de Cores)", "Color Boost (Color Profile)", "Color Boost (Perfil de Colores)", "Усиление цвета (Цветовой профиль)");
        add("Realce sutil de cor zero-pass no shader de apresentação", "Subtle zero-pass color enhancement in presentation shader", "Realce sutil de color zero-pass en el shader de presentación", "Мягкое улучшение цвета zero-pass в шейдере вывода");
        add("Aprimoramento de cor em tempo real fundido no blit Vulkan", "Real-time color enhancement fused in Vulkan blit", "Mejora de color en tiempo real fusionada en blit Vulkan", "Улучшение цвета в реальном времени в Vulkan blit");
        add("Natural (Sutil)", "Natural (Subtle)", "Natural (Sutil)", "Естественный (Мягкий)");
        add("Vívido (Vibrante)", "Vivid (Vibrant)", "Vívido (Vibrante)", "Насыщенный (Яркий)");
        add("Vívido (Saturado)", "Vivid (Saturated)", "Vívido (Saturado)", "Насыщенный (Сочный)");
        add("Frio (Nórdico)", "Cool (Nordic)", "Frío (Nórdico)", "Холодный (Нордический)");
        add("Natural", "Natural", "Natural", "Естественный");
        add("Vívido", "Vivid", "Vívido", "Насыщенный");
        add("Frio", "Cool", "Frío", "Холодный");
        add("Nitidez (Sharpening)", "Sharpness (Sharpening)", "Nitidez (Sharpening)", "Резкость (Sharpening)");
        add("Desligado (0%)", "Off (0%)", "Desactivado (0%)", "Выкл. (0%)");
        add("Off (0%)", "Off (0%)", "Off (0%)", "Выкл. (0%)");
        add("Normal", "Normal", "Normal", "Обычный");
        add("Adaptativo", "Adaptive", "Adaptativo", "Адаптивный");
        add("Tipo de Nitidez", "Sharpening Type", "Tipo de Nitidez", "Тип резкости");
        add("Alterna entre nitidez Normal e Adaptativo",
            "Switch between Normal and Adaptive sharpening",
            "Alterna entre nitidez Normal y Adaptativo",
            "Переключает между Обычной и Адаптивной резкостью");

        /* ==================== PERFORMANCE SUB-TAB ==================== */
        add("Driver Gráfico (Vulkan / Adrenotools)", "Graphics Driver (Vulkan / Adrenotools)", "Controlador Gráfico (Vulkan / Adrenotools)", "Графический драйвер (Vulkan / Adrenotools)");
        add("Driver Gráfico Vulkan", "Vulkan Graphics Driver", "Controlador Gráfico Vulkan", "Графический драйвер Vulkan");
        add("Use driver nativo do sistema ou importe Turnip/Qualcomm (.zip)",
            "Use system native driver or import Turnip/Qualcomm (.zip)",
            "Usa el controlador nativo del sistema o importa Turnip/Qualcomm (.zip)",
            "Используйте системный драйвер или импортируйте Turnip/Qualcomm (.zip)");
        add("Carrega drivers Vulkan customizados (.zip) via libadrenotools antes do MALVYR 9", "Loads custom Vulkan drivers (.zip) via libadrenotools before MALVYR 9", "Carga drivers Vulkan personalizados (.zip) vía libadrenotools antes de MALVYR 9", "Загружает кастомные Vulkan-драйверы (.zip) через libadrenotools перед MALVYR 9");
        add("Importar Driver (.zip)", "Import Driver (.zip)", "Importar Driver (.zip)", "Импорт драйвера (.zip)");
        add("Importar (.zip)", "Import (.zip)", "Importar (.zip)", "Импорт (.zip)");
        add("Remover Driver", "Remove Driver", "Eliminar Driver", "Удалить драйвер");
        add("Driver removido: ", "Driver removed: ", "Driver eliminado: ", "Драйвер удалён: ");
        add("Gerenciar Driver Gráfico", "Manage Graphics Driver", "Gestionar Controlador Gráfico", "Управление драйвером GPU");
        add("Driver do sistema ativo", "System driver active", "Controlador del sistema activo", "Активен системный драйвер");
        add("Driver do Sistema (Padrão)", "System Driver (Default)", "Driver del Sistema (Por defecto)", "Системный драйвер (По умолч.)");
        add("Limite de FPS", "FPS Limit", "Límite de FPS", "Ограничение FPS");
        add("Sincroniza Havok fMaxTime automaticamente", "Automatically syncs Havok fMaxTime", "Sincroniza Havok fMaxTime automáticamente", "Автоматически синхронизирует Havok fMaxTime");
        add("Limite de Memória (MALVYR 9 VRAM)", "Memory Limit (MALVYR 9 VRAM)", "Límite de Memoria (MALVYR 9 VRAM)", "Лимит памяти (MALVYR 9 VRAM)");
        add("Limite de Memória Gráfica (VRAM)", "Graphics Memory Limit (VRAM)", "Límite de Memoria Gráfica (VRAM)", "Лимит видеопамяти (VRAM)");
        add("Automático evita swap/zram com mods soltos de textura", "Auto prevents swap/zram spikes with loose texture mods", "Automático evita swap/zram con mods de texturas sueltas", "Авто предотвращает своп/zram с модами на текстуры");
        add("Automático escolhe de forma segura até 2.5 GB conforme RAM", "Auto safely selects up to 2.5 GB based on RAM", "Automático elige de forma segura hasta 2.5 GB según la RAM", "Авто безопасно выбирает до 2.5 ГБ по объёму ОЗУ");
        add("Automático (Recomendado)", "Auto (Recommended)", "Automático (Recomendado)", "Авто (Рекомендуется)");
        add("Limite de Texturas (Mip Cap)", "Texture Limit (Mip Cap)", "Límite de Texturas (Mip Cap)", "Лимит текстур (Mip Cap)");
        add("Reduz uso de VRAM em texturas soltas 2K/4K com zero custo de CPU", "Reduces VRAM usage on loose 2K/4K textures with zero CPU cost", "Reduce el uso de VRAM en texturas sueltas 2K/4K con cero costo de CPU", "Снижает расход VRAM на 2K/4K текстурах без нагрузки на CPU");
        add("Reduz uso de RAM/VRAM descartando mips gigantes no carregamento", "Reduces RAM/VRAM usage by dropping huge mips on load", "Reduce el uso de RAM/VRAM descartando mips gigantes al cargar", "Снижает расход RAM/VRAM, отбрасывая крупные mip-уровни при загрузке");
        add("512 px (Baixa Memória)", "512 px (Low Memory)", "512 px (Poca Memoria)", "512 px (Мало памяти)");
        add("1024px (Leve / Recomendado)", "1024px (Light / Recommended)", "1024px (Ligero / Recomendado)", "1024px (Лёгкий / Рекомендуется)");
        add("2048px (Equilibrado)", "2048px (Balanced)", "2048px (Equilibrado)", "2048px (Сбалансированный)");
        add("2048 px (Alta Memória)", "2048 px (High Memory)", "2048 px (Alta Memoria)", "2048 px (Много памяти)");
        add("Original (Sem limite)", "Original (No limit)", "Original (Sin límite)", "Оригинал (Без лимита)");
        add("Motor de Texturas (MTE)", "Texture Engine (MTE)", "Motor de Texturas (MTE)", "Движок текстур (MTE)");
        add("Transcodificação BCn", "BCn Transcoding", "Transcodificación BCn", "Транскодирование BCn");
        add("Formato usado quando a GPU não expõe BCn nativo (ASTC 4x4 ou ETC2 32-bit)",
            "Format used when the GPU lacks native BCn (ASTC 4x4 or 32-bit ETC2)",
            "Formato usado cuando la GPU no expone BCn nativo (ASTC 4x4 o ETC2 32-bit)",
            "Формат при отсутствии нативного BCn в GPU (ASTC 4x4 или 32-bit ETC2)");
        add("Transcodificação direta BCn -> ASTC 4x4 1-pass na GPU (bypass automático com BCn nativo)",
            "Direct 1-pass GPU BCn -> ASTC 4x4 transcoding (auto-bypass with native BCn)",
            "Transcodificación directa BCn -> ASTC 4x4 en 1 paso en GPU (bypass automático con BCn nativo)",
            "Прямое 1-проходное транскодирование BCn -> ASTC 4x4 на GPU (автообход при нативном BCn)");
        add("MTE GPU (Automático — Recomendado)", "MTE GPU (Auto — Recommended)", "MTE GPU (Automático — Recomendado)", "MTE GPU (Авто — Рекомендуется)");
        add("Auto (Padrão)", "Auto (Default)", "Automático (Por defecto)", "Авто (По умолч.)");
        add("Auto", "Auto", "Auto", "Авто");
        add("ASTC v3 (FP16 + INT8)", "ASTC v3 (FP16 + INT8)", "ASTC v3 (FP16 + INT8)", "ASTC v3 (FP16 + INT8)");
        add("ASTC v2 (FP16)", "ASTC v2 (FP16)", "ASTC v2 (FP16)", "ASTC v2 (FP16)");
        add("ASTC v1 (Legado FP16)", "ASTC v1 (Legacy FP16)", "ASTC v1 (Legado FP16)", "ASTC v1 (Устаревший FP16)");
        add("ETC2 (32-bit — Compatibilidade)", "ETC2 (32-bit — Compatibility)", "ETC2 (32-bit — Compatibilidad)", "ETC2 (32-bit — Совместимость)");
        add("Tamanho do Cache BCn", "BCn Cache Size", "Tamaño de Caché BCn", "Размер кэша BCn");
        add("Tamanho do Cache de Texturas (BCn)", "Texture Cache Size (BCn)", "Tamaño del Caché de Texturas (BCn)", "Размер кэша текстур (BCn)");
        add("Armazena texturas convertidas para evitar travadinhas ao revisitar regiões (até 4 MB/textura)",
            "Stores converted textures to prevent stutters when revisiting regions (up to 4 MB/texture)",
            "Almacena texturas convertidas para evitar tirones al revisitar regiones (hasta 4 MB/textura)",
            "Кэширует конвертированные текстуры для устранения фризов при повторном входе в локации (до 4 МБ/текстура)");
        add("256 MB (Econômico)", "256 MB (Compact)", "256 MB (Económico)", "256 МБ (Экономный)");
        add("512 MB (Equilibrado)", "512 MB (Balanced)", "512 MB (Equilibrado)", "512 МБ (Сбалансированный)");
        add("1 GB (Recomendado)", "1 GB (Recommended)", "1 GB (Recomendado)", "1 ГБ (Рекомендуется)");
        add("2 GB (Mapa Completo + Mods)", "2 GB (Full Map + Mods)", "2 GB (Mapa Completo + Mods)", "2 ГБ (Вся карта + Моды)");
        add("Gerenciar Cache Gráfico", "Manage Graphics Cache", "Gestionar Caché Gráfica", "Управление кэшем графики");
        add("Limpar Cache", "Clear Cache", "Limpiar Caché", "Очистить кэш");
        add("Limpar Shaders", "Clear Shaders", "Limpiar Shaders", "Очистить шейдеры");
        add("Limpar Cache Gráfico", "Clear Graphics Cache", "Limpiar Caché Gráfica", "Очистить кэш графики");
        add("Limpar Shaders por Driver", "Clear Shaders by Driver", "Limpiar Shaders por Driver", "Очистить шейдеры по драйверу");
        add("Nenhum cache de shader encontrado.", "No shader cache found.", "No se encontró ninguna caché de shaders.", "Кэш шейдеров не найден.");
        add("Cache de shaders limpo para: ", "Shader cache cleared for: ", "Caché de shaders limpiada para: ", "Кэш шейдеров очищен для: ");
        add("Deseja apagar o cache de texturas BCn e o cache binário de shaders Vulkan? Eles serão reconstruídos automaticamente na próxima vez que abrir o jogo.",
            "Delete the BCn texture cache and Vulkan binary shader cache? They will be rebuilt automatically next time you launch the game.",
            "¿Deseas borrar la caché de texturas BCn y la caché binaria de shaders Vulkan? Se reconstruirán automáticamente la próxima vez que abras el juego.",
            "Удалить кэш текстур BCn и бинарный кэш шейдеров Vulkan? Они автоматически пересоберутся при следующем запуске игры.");
        add("Limpar o cache pode causar travamentos temporários nas primeiras sessões após a limpeza, enquanto os shaders e texturas são recompilados.\n\nRecomendamos usar esta opção apenas em caso de falhas gráficas ou travamentos. Deseja continuar?",
            "Clearing the cache may cause temporary stutters during the first sessions afterward while shaders and textures are recompiled.\n\nWe recommend using this option only in case of graphical glitches or stutters. Do you want to continue?",
            "Limpiar el caché puede causar tirones temporales en las primeras sesiones después de la limpieza mientras se recompilan los shaders y texturas.\n\nRecomendamos usar esta opción solo en caso de fallos gráficos o tirones. ¿Deseas continuar?",
            "Очистка кэша может вызвать временные фризы в первых сессиях, пока шейдеры и текстуры компилируются заново.\n\nРекомендуем использовать это только при графических артефактах или фризах. Продолжить?");
        add("Cache gráfico limpo com sucesso.", "Graphics cache cleared successfully.", "Caché gráfica limpiada correctamente.", "Графический кэш успешно очищен.");
        add("Driver alterado. O cache binário do driver customizado será recompilado automaticamente.",
            "Driver changed. The custom driver binary cache will be automatically recompiled.",
            "Controlador cambiado. El caché binario del controlador personalizado se recompilará automáticamente.",
            "Драйвер изменён. Бинарный кэш кастомного драйвера пересоберётся автоматически.");
        add("Compilando shaders", "Compiling shaders", "Compilando shaders", "Компиляция шейдеров");
        add("Shaders prontos", "Shaders ready", "Shaders listos", "Шейдеры готовы");
        add("Compilar Shaders", "Compile Shaders", "Compilar Shaders", "Компилировать шейдеры");
        add("Pré-Compilar Shaders", "Pre-Compile Shaders", "Precompilar Shaders", "Предкомпиляция шейдеров");
        add("Compila shaders antecipadamente para evitar travamentos e lentidão durante a gameplay (MALVYR 9)",
            "Pre-compiles shaders to avoid stuttering and slowdowns during gameplay (MALVYR 9)",
            "Compila shaders por adelantado para evitar tirones y lentitud durante el juego (MALVYR 9)",
            "Заранее компилирует шейдеры, чтобы избежать фризов и тормозов в игре (MALVYR 9)");
        add("COMPILAÇÃO DE SHADERS", "SHADER COMPILATION", "COMPILACIÓN DE SHADERS", "КОМПИЛЯЦИЯ ШЕЙДЕРОВ");
        add("Compilando Shaders do Skyrim (MALVYR 9)", "Compiling Skyrim Shaders (MALVYR 9)", "Compilando Shaders de Skyrim (MALVYR 9)", "Компиляция шейдеров Skyrim (MALVYR 9)");
        add("A compilação de shaders prepara os gráficos para o seu aparelho. Esse processo pode levar alguns minutos, mas é necessário para evitar travamentos e lentidão durante a gameplay.",
            "Shader compilation prepares graphics for your device. This process may take a few minutes, but it is necessary to prevent stuttering and slowdowns during gameplay.",
            "La compilación de shaders prepara los gráficos para tu dispositivo. Este proceso puede tardar unos minutos, pero es necesario para evitar tirones y lentitud durante el juego.",
            "Компиляция шейдеров подготавливает графику под ваше устройство. Это может занять несколько минут, но необходимо для устранения фризов и тормозов во время игры.");
        add("Lendo BSAs (Skyrim, Update, DLCs) e preparando compiladores paralelos...",
            "Reading BSAs (Skyrim, Update, DLCs) and preparing parallel compilers...",
            "Leyendo BSAs (Skyrim, Update, DLCs) y preparando compiladores paralelos...",
            "Чтение BSA (Skyrim, Update, DLC) и подготовка параллельных компиляторов...");
        add("O progresso já compilado é salvo mesmo se você cancelar.",
            "Compiled progress is saved even if you cancel.",
            "El progreso ya compilado se guarda incluso si cancelas.",
            "Скомпилированный прогресс сохраняется, даже если вы нажмёте отмену.");
        add("Cancelando e salvando progresso compilado...",
            "Canceling and saving compiled progress...",
            "Cancelando y guardando el progreso compilado...",
            "Отмена и сохранение скомпилированного прогресса...");
        add("Compilados agora: %d  |  Já em cache: %d",
            "Compiled now: %d  |  Already cached: %d",
            "Compilados ahora: %d  |  Ya en caché: %d",
            "Скомпилировано сейчас: %d  |  Уже в кэше: %d");
        add("Shaders compilados com sucesso! (%d novos, %d em cache)",
            "Shaders compiled successfully! (%d new, %d cached)",
            "¡Shaders compilados con éxito! (%d nuevos, %d en caché)",
            "Шейдеры успешно скомпилированы! (%d новых, %d в кэше)");
        add("Compilação interrompida. Progresso salvo (%d novos, %d em cache).",
            "Compilation stopped. Progress saved (%d new, %d cached).",
            "Compilación detenida. Progreso guardado (%d nuevos, %d en caché).",
            "Компиляция остановлена. Прогресс сохранён (%d новых, %d в кэше).");
        add("Falha ao pré-compilar shaders (código ", "Failed to pre-compile shaders (code ", "Error al precompilar shaders (código ", "Ошибка предкомпиляции шейдеров (код ");
        add("Skyrim - Shaders.bsa não encontrado em Data/.", "Skyrim - Shaders.bsa not found in Data/.", "No se encontró Skyrim - Shaders.bsa en Data/.", "Skyrim - Shaders.bsa не найден в Data/.");
        add("Preparando Shaders...", "Preparing Shaders...", "Preparando Shaders...", "Подготовка шейдеров...");
        add("Verificando e aquecendo cache de shaders para iniciar o jogo...",
            "Verifying and warming shader cache before launching...",
            "Verificando y preparando caché de shaders antes de iniciar...",
            "Проверка и прогрев кэша шейдеров перед запуском...");
        add("Aviso de Compilação de Shaders", "Shader Compilation Notice", "Aviso de Compilación de Shaders", "Индикатор компиляции шейдеров");
        add("Exibe indicador giratório com porcentagem na tela enquanto shaders estiverem compilando",
            "Shows a spinning indicator with percentage on screen while shaders are compiling",
            "Muestra un indicador giratorio con porcentaje en pantalla mientras se compilan shaders",
            "Показывает на экране индикатор с процентами во время компиляции шейдеров");
        add("Grade de Células (uGridsToLoad)", "Cell Grid (uGridsToLoad)", "Cuadrícula de Celdas (uGridsToLoad)", "Сетка ячеек (uGridsToLoad)");
        add("Padrão: 5 (5x5, buffer 36). Reduzir para 3 (3x3, buffer 16) corta 64% das células ativas, mas pode quebrar o jogo e prejudicar saves",
            "Default: 5 (5x5, buffer 36). Reducing to 3 (3x3, buffer 16) cuts 64% of active cells, but can break the game and harm saves",
            "Por defecto: 5 (5x5, buffer 36). Reducir a 3 (3x3, buffer 16) recorta 64% de las celdas activas, pero puede romper el juego y dañar partidas guardadas",
            "По умолч.: 5 (5x5, буфер 36). Снижение до 3 (3x3, буфер 16) убирает 64% активных ячеек, но может сломать игру и сохранения");
        add("5 — Padrão (5x5, 25 células)", "5 — Default (5x5, 25 cells)", "5 — Por defecto (5x5, 25 celdas)", "5 — По умолч. (5x5, 25 ячеек)");
        add("3 — Reduzido (3x3, 9 células, +FPS)", "3 — Reduced (3x3, 9 cells, +FPS)", "3 — Reducido (3x3, 9 celdas, +FPS)", "3 — Сниженный (3x3, 9 ячеек, +FPS)");
        add("Confirmar alteração de uGridsToLoad", "Confirm uGridsToLoad Change", "Confirmar cambio de uGridsToLoad", "Подтвердить изменение uGridsToLoad");
        add("Tem certeza que deseja alterar uGridsToLoad para ", "Are you sure you want to change uGridsToLoad to ", "¿Seguro que deseas cambiar uGridsToLoad a ", "Вы уверены, что хотите изменить uGridsToLoad на ");
        add("Alterar uGridsToLoad pode quebrar scripts, missões ou física do jogo e prejudicar ou impedir o carregamento de saves existentes. Recomendado apenas para Novo Jogo ou testes.",
            "Changing uGridsToLoad can break game scripts, quests, or physics and may corrupt or prevent loading existing saves. Recommended only for a New Game or testing.",
            "Cambiar uGridsToLoad puede romper scripts, misiones o la física del juego y dañar o impedir la carga de partidas existentes. Recomendado solo para Partida Nueva o pruebas.",
            "Изменение uGridsToLoad может сломать скрипты, квесты или физику и повредить существующие сохранения. Рекомендуется только для Новой игры или тестов.");
        add("VSync", "VSync", "VSync", "VSync");
        add("Sincronização vertical (evita tearing)", "Vertical sync (prevents tearing)", "Sincronización vertical (evita tearing)", "Вертикальная синхронизация (убирает разрывы)");
        add("Shaders Assíncronos (M9Async)", "Async Shaders (M9Async)", "Shaders Asíncronos (M9Async)", "Асинхронные шейдеры (M9Async)");
        add("Compilação Assíncrona de Shaders (M9Async)", "Async Shader Compilation (M9Async)", "Compilación Asíncrona de Shaders (M9Async)", "Асинхронная компиляция шейдеров (M9Async)");
        add("Reduz engasgos ao compilar shaders Vulkan", "Reduces stutter while compiling Vulkan shaders", "Reduce tirones al compilar shaders Vulkan", "Уменьшает фризы при компиляции шейдеров Vulkan");
        add("Compila pipelines 3D em segundo plano (M9Async) sem travar a tela ou menus",
            "Compiles 3D pipelines in the background (M9Async) without freezing screen or menus",
            "Compila pipelines 3D en segundo plano (M9Async) sin congelar pantalla o menús",
            "Компилирует 3D-конвейеры в фоне (M9Async) без зависаний экрана и меню");
        add("Relógio Calibrado pelo Sistema (CLOCK_MONOTONIC)",
            "System-Calibrated Clock (CLOCK_MONOTONIC)",
            "Reloj Calibrado por el Sistema (CLOCK_MONOTONIC)",
            "Системные калиброванные часы (CLOCK_MONOTONIC)");
        add("Corrige câmera lenta ou animações travadas em Exynos/Custom ROMs (ativo por padrão)",
            "Fixes slow-motion or stuck animations on Exynos/Custom ROMs (on by default)",
            "Corrige cámara lenta o animaciones trabadas en Exynos/Custom ROMs (activado por defecto)",
            "Исправляет замедление или зависшие анимации на Exynos/кастомных прошивках (вкл. по умолчанию)");
        add("RAM Saver (Limpeza Dinâmica)",
            "RAM Saver (Dynamic Cleanup)",
            "RAM Saver (Limpieza Dinámica)",
            "RAM Saver (Динамическая очистка)");
        add("Libera memória ociosa automaticamente (ativo por padrão em ≤ 4 GB)",
            "Automatically reclaims idle memory (on by default on ≤ 4 GB)",
            "Libera memoria inactiva automáticamente (activo por defecto en ≤ 4 GB)",
            "Автоматически освобождает неиспользуемую память (вкл. по умолчанию при ≤ 4 ГБ)");
        add("MALVYR 9 HUD", "MALVYR 9 HUD", "MALVYR 9 HUD", "MALVYR 9 HUD");
        add("Exibe barra nativa Vulkan (FPS, frametime, GPU, memória)", "Shows native Vulkan HUD (FPS, frametime, GPU, memory)", "Muestra barra nativa Vulkan (FPS, frametime, GPU, memoria)", "Показывает нативный HUD Vulkan (FPS, время кадра, GPU, память)");

        /* ==================== CONTROLS TAB ==================== */
        add("Controle Virtual na Tela", "On-Screen Virtual Gamepad", "Control Virtual en Pantalla", "Виртуальный геймпад на экране");
        add("Exibe gamepad Xbox virtual sobre o jogo", "Shows virtual Xbox gamepad overlay in-game", "Muestra gamepad Xbox virtual sobre el juego", "Показывает виртуальный геймпад Xbox поверх игры");
        add("Exibe controles virtuais transparentes na tela durante o jogo", "Shows transparent virtual controls on screen during gameplay", "Muestra controles virtuales transparentes en pantalla durante el juego", "Показывает полупрозрачное сенсорное управление во время игры");
        add("Ocultar ao Conectar Controle Físico", "Auto-Hide on Physical Gamepad", "Ocultar al Conectar Mando Físico", "Скрывать при подключении геймпада");
        add("Ocultar ao Detectar Controle Físico", "Hide on Physical Controller Detected", "Ocultar al Detectar Mando Físico", "Скрывать при обнаружении геймпада");
        add("Esconde os botões virtuais quando um controle BT/USB está ativo", "Hides virtual buttons when a BT/USB gamepad is active", "Oculta los botones virtuales cuando hay un mando BT/USB activo", "Скрывает экранные кнопки при активном BT/USB-геймпаде");
        add("Esconde automaticamente os botões virtuais quando um controle Bluetooth/USB está conectado",
            "Automatically hides virtual buttons when a Bluetooth/USB controller is connected",
            "Oculta automáticamente los botones virtuales cuando un mando Bluetooth/USB está conectado",
            "Автоматически скрывает экранные кнопки при подключении Bluetooth/USB-геймпада");
        add("Personalizar Layout dos Controles", "Customize Controls Layout", "Personalizar Diseño de Controles", "Настроить раскладку управления");
        add("Personalizar Controles (Na Tela)", "Customize Controls (On Screen)", "Personalizar Controles (En Pantalla)", "Настроить кнопки (На экране)");
        add("Customizador de Botões Virtuais", "Virtual Button Customizer", "Personalizador de Botones Virtuales", "Редактор виртуальных кнопок");
        add("Posição, tamanho, cor, ícone, rotação, câmera FPS e botão de Console", "Position, size, color, icon, rotation, FPS camera & Console button", "Posición, tamaño, color, ícono, rotación, cámara FPS y botón de Consola", "Позиция, размер, цвет, иконка, поворот, камера FPS и кнопка Консоли");
        add("Abrir Editor", "Open Editor", "Abrir Editor", "Открыть редактор");
        add("Abrir Mapeador", "Open Mapper", "Abrir Mapeador", "Настроить кнопки");
        add("Mapeador de Botões (Controle Físico)", "Button Mapper (Physical Controller)", "Mapeador de Botones (Mando Físico)", "Назначение кнопок (Физ. геймпад)");
        add("Opacidade Global", "Global Opacity", "Opacidad Global", "Общая прозрачность");
        add("Transparência geral dos botões virtuais", "Overall transparency of virtual buttons", "Transparencia general de los botones virtuales", "Общая прозрачность виртуальных кнопок");
        add("Escala Global", "Global Scale", "Escala Global", "Общий масштаб");
        add("Tamanho proporcional de todos os controles virtuais", "Proportional size of all virtual controls", "Tamaño proporcional de todos los controles virtuales", "Пропорциональный размер всех экранных кнопок");
        add("Zona Morta: Analógico Esquerdo", "Deadzone: Left Analog", "Zona Muerta: Analógico Izquierdo", "Мёртвая зона: Левый стик");
        add("Zona Morta: Analógico Direito", "Deadzone: Right Analog", "Zona Muerta: Analógico Derecho", "Мёртвая зона: Правый стик");
        add("Zona Morta: Gatilhos (LT/RT)", "Deadzone: Triggers (LT/RT)", "Zona Muerta: Gatillos (LT/RT)", "Мёртвая зона: Курки (LT/RT)");
        add("Sensibilidade da Câmera", "Camera Sensitivity", "Sensibilidad de Cámara", "Чувствительность камеры");
        add("Sensibilidade da Mira", "Aim Sensitivity", "Sensibilidad de Mira", "Чувствительность обзора");
        add("Aprimorar Precisão", "Enhance Precision", "Mejorar Precisión", "Повысить точность");
        add("Suaviza micro-movimentos da mira na tela mantendo giros rápidos instantâneos",
            "Smooths micro-movements of screen aim while keeping fast turns instant",
            "Suaviza micromovimientos de la mira en pantalla manteniendo giros rápidos instantáneos",
            "Сглаживает микродвижения камеры на экране, сохраняя мгновенные быстрые повороты");
        add("Controle Físico (Bluetooth / USB)", "Physical Controller (Bluetooth / USB)", "Mando Físico (Bluetooth / USB)", "Физический геймпад (Bluetooth / USB)");
        add("Controle Físico (Motor XInput)", "Physical Controller (XInput Engine)", "Mando Físico (Motor XInput)", "Физический геймпад (XInput)");
        add("Nenhum controle físico detectado no momento.", "No physical controller detected right now.", "Ningún mando físico detectado en este momento.", "Физический геймпад сейчас не обнаружен.");
        add("Nenhum controle físico ativo", "No active physical controller", "Ningún mando físico activo", "Нет активного физического геймпада");
        add("Ativo no Motor:", "Active in Engine:", "Activo en el Motor:", "Активен в движке:");
        add("Detectado no Android (aguardando sincronia nativa): ", "Detected on Android (awaiting native sync): ", "Detectado en Android (esperando sincronización nativa): ", "Обнаружен в Android (ожидание синхронизации): ");
        add("↻ Sincronizar", "↻ Sync", "↻ Sincronizar", "↻ Синхр.");
        add("Teste ao Vivo (aperte um botão do controle físico)", "Live Test (press a physical gamepad button)", "Prueba en Vivo (pulsa un botón del mando físico)", "Тест в реальном времени (нажмите кнопку на геймпаде)");

        /* ==================== ON SCREEN (NA TELA) TAB ==================== */
        add("Exibir Telemetria na Tela", "Show On-Screen Telemetry", "Mostrar Telemetría en Pantalla", "Показать телеметрию на экране");
        add("Exibir Overlay na Tela", "Show On-Screen Overlay", "Mostrar Superposición en Pantalla", "Показать оверлей на экране");
        add("Exibir Sobreposição na Tela", "Show On-Screen Overlay", "Mostrar Superposición en Pantalla", "Показать оверлей на экране");
        add("Sobreposição de Métricas", "Metrics Overlay", "Superposición de Métricas", "Оверлей метрик");
        add("Sincronizado diretamente com as opções do Launcher", "Synced directly with Launcher options", "Sincronizado directamente con las opciones del Launcher", "Синхронизируется напрямую с настройками лаунчера");
        add("Métricas Visíveis", "Visible Metrics", "Métricas Visibles", "Отображаемые метрики");
        add("Ativa a barra arrastável de informações durante o jogo", "Enables draggable info bar during gameplay", "Activa la barra arrastrable de información durante el juego", "Включает перетаскиваемую панель статистики во время игры");
        add("HUD flutuante arrastável durante o jogo (FPS, CPU, RAM, Bateria)", "Draggable floating HUD in-game (FPS, CPU, RAM, Battery)", "HUD flotante arrastrable en el juego (FPS, CPU, RAM, Batería)", "Перетаскиваемая панель в игре (FPS, CPU, RAM, Батарея)");
        add("Tamanho da Telemetria", "Telemetry Size", "Tamaño de Telemetría", "Размер телеметрии");
        add("Tamanho do Overlay", "Overlay Size", "Tamaño de Superposición", "Размер оверлея");
        add("Tamanho do Texto", "Text Size", "Tamaño del Texto", "Размер текста");
        add("Tamanho da fonte da caixa de telemetria", "Font size of the telemetry box", "Tamaño de fuente de la caja de telemetría", "Размер шрифта панели телеметрии");
        add("Escala do texto do monitor na tela", "Text scale of the on-screen monitor", "Escala del texto del monitor en pantalla", "Масштаб текста монитора на экране");
        add("Pequeno", "Small", "Pequeño", "Маленький");
        add("Grande", "Large", "Grande", "Крупный");
        add("FPS", "FPS", "FPS", "FPS");
        add(" FPS", " FPS", " FPS", " FPS");
        add(" FPS).", " FPS).", " FPS).", " FPS).");
        add("Quadros por segundo em tempo real", "Real-time frames per second", "Fotogramas por segundo en tiempo real", "Кадров в секунду в реальном времени");
        add("Uso de CPU", "CPU Usage", "Uso de CPU", "Загрузка CPU");
        add("Percentual de uso do processador", "Processor usage percentage", "Porcentaje de uso del procesador", "Процент загрузки процессора");
        add("Uso de RAM", "RAM Usage", "Uso de RAM", "Использование ОЗУ");
        add("Memória RAM ocupada pelo jogo", "RAM memory used by the game", "Memoria RAM usada por el juego", "Объём ОЗУ, занятый игрой");
        add("Temperatura da Bateria", "Battery Temperature", "Temperatura de Batería", "Температура батареи");
        add("Temperatura (°C)", "Temperature (°C)", "Temperatura (°C)", "Температура (°C)");
        add("Temperatura atual do aparelho (°C)", "Current device temperature (°C)", "Temperatura actual del dispositivo (°C)", "Текущая температура устройства (°C)");
        add("Cor:", "Color:", "Color:", "Цвет:");
        add("Cor", "Color", "Color", "Цвет");
        add("Branco", "White", "Blanco", "Белый");
        add("Ciano", "Cyan", "Cian", "Голубой");
        add("Verde", "Green", "Verde", "Зелёный");
        add("Âmbar", "Amber", "Ámbar", "Янтарный");
        add("Vermelho", "Red", "Rojo", "Красный");
        add("Roxo", "Purple", "Púrpura", "Фиолетовый");
        add("Rosa", "Pink", "Rosa", "Розовый");

        /* ==================== GENERAL (GERAL) TAB & INFO/LEGAL ==================== */
        add("Tema do Launcher", "Launcher Theme", "Tema del Launcher", "Тема лаунчера");
        add("Tema e Plano de Fundo", "Theme & Wallpaper", "Tema y Fondo de Pantalla", "Тема и фон");
        add("Alterna entre o tema escuro (Chuva) e o tema claro (Neve)", "Switches between dark (Rain) and light (Snow) themes", "Alterna entre el tema oscuro (Lluvia) y el tema claro (Nieve)", "Переключает между тёмной (Дождь) и светлой (Снег) темами");
        add("Alterna entre Chuva/Neve e permite escolher uma imagem personalizada para o fundo do launcher",
            "Switches between Rain/Snow and lets you pick a custom wallpaper for the launcher",
            "Alterna entre Lluvia/Nieve y permite elegir una imagen personalizada para el fondo del launcher",
            "Переключает Дождь/Снег и позволяет выбрать собственное фоновое изображение лаунчера");
        add("Plano de Fundo", "Wallpaper", "Fondo", "Фон");
        add("Plano de Fundo ✓", "Wallpaper ✓", "Fondo ✓", "Фон ✓");
        add("Plano de fundo do launcher atualizado!", "Launcher wallpaper updated!", "¡Fondo del launcher actualizado!", "Фон лаунчера обновлён!");
        add("Plano de fundo padrão restaurado.", "Default wallpaper restored.", "Fondo predeterminado restaurado.", "Стандартный фон восстановлен.");
        add("Não foi possível carregar a imagem selecionada.", "Could not load the selected image.", "No se pudo cargar la imagen seleccionada.", "Не удалось загрузить выбранное изображение.");
        add("Chuva (Escuro)", "Rain (Dark)", "Lluvia (Oscuro)", "Дождь (Тёмная)");
        add("Neve (Claro)", "Snow (Light)", "Nieve (Claro)", "Снег (Светлая)");
        add("Idioma do Jogo", "Game Language", "Idioma del Juego", "Язык игры");
        add("Altera sLanguage no Skyrim.ini conforme os idiomas disponíveis na pasta Data", "Changes sLanguage in Skyrim.ini using languages available in Data", "Cambia sLanguage en Skyrim.ini según los idiomas disponibles en Data", "Меняет sLanguage в Skyrim.ini по доступным языкам в папке Data");
        add("Mapa Touch", "Touch Map", "Mapa Táctil", "Сенсорная карта");
        add("Oculta os controles no mapa e permite mover/pinçar zoom com os dedos", "Hides gamepad on map and enables finger pan/pinch-to-zoom", "Oculta controles en el mapa y permite mover/hacer zoom con pinza", "Скрывает геймпад на карте и включает жесты перемещения/масштаба");
        add("Amplificador de Áudio", "Audio Amplifier", "Amplificador de Audio", "Усилитель звука");
        add("Aumenta o volume geral do jogo em 2 níveis com limitador suave (sem distorção)", "Boosts overall game volume in 2 levels with soft limiter (no distortion)", "Aumenta el volumen general del juego en 2 niveles con limitador suave (sin distorsión)", "Увеличивает громкость игры в 2 уровня с мягким лимитером (без искажений)");
        add("Nível 1 (+12 dB)", "Level 1 (+12 dB)", "Nivel 1 (+12 dB)", "Уровень 1 (+12 дБ)");
        add("Nível 2 (+18 dB)", "Level 2 (+18 dB)", "Nivel 2 (+18 dB)", "Уровень 2 (+18 дБ)");
        add("Desativar Vídeo Bink", "Disable Bink Intro Video", "Desactivar Video Bink", "Отключить вступительное видео Bink");
        add("Pula o vídeo de introdução (BGS_Logo.bik) ao iniciar", "Skips intro video (BGS_Logo.bik) at startup", "Omite el video de introducción (BGS_Logo.bik) al iniciar", "Пропускает вступительный ролик (BGS_Logo.bik) при запуске");
        add("Pasta do Skyrim LE", "Skyrim LE Folder", "Carpeta de Skyrim LE", "Папка Skyrim LE");
        add("Selecionar Pasta", "Select Folder", "Seleccionar Carpeta", "Выбрать папку");
        add("Conceder Acesso", "Grant Access", "Conceder Acceso", "Выдать доступ");
        add("Nenhuma pasta selecionada", "No folder selected", "Ninguna carpeta seleccionada", "Папка не выбрана");
        add("Nenhuma pasta selecionada.", "No folder selected.", "Ninguna carpeta seleccionada.", "Папка не выбрана.");
        add("✓ Instalação válida (SKYRECOM/ pronto)", "✓ Valid installation (SKYRECOM/ ready)", "✓ Instalación válida (SKYRECOM/ listo)", "✓ Установка подтверждена (SKYRECOM/ готов)");
        add("Pasta inexistente ou inacessível: ", "Folder missing or inaccessible: ", "Carpeta inexistente o inaccesible: ", "Папка не найдена или недоступна: ");
        add("Pasta obrigatória ausente: Data/", "Required folder missing: Data/", "Falta carpeta obligatoria: Data/", "Отсутствует обязательная папка: Data/");
        add("Arquivo ausente: Data/", "Missing file: Data/", "Archivo faltante: Data/", "Отсутствует файл: Data/");
        add("Arquivo BSA ausente: Data/", "Missing BSA file: Data/", "Archivo BSA faltante: Data/", "Отсутствует BSA-файл: Data/");
        add("Permissão de acesso a todos os arquivos pendente.", "All-files storage permission pending.", "Permiso de acceso a todos los archivos pendiente.", "Ожидается разрешение на доступ ко всем файлам.");
        add("O SKYRECOM LE precisa de permissão de acesso a todos os arquivos para ler o Skyrim LE, saves e instalar mods.",
            "SKYRECOM LE needs all-files storage permission to read Skyrim LE, saves, and install mods.",
            "SKYRECOM LE necesita permiso de acceso a todos los archivos para leer Skyrim LE, partidas e instalar mods.",
            "SKYRECOM LE требуется разрешение на доступ ко всем файлам для чтения Skyrim LE, сохранений и установки модов.");
        add("Executável encontrado está empacotado (Steamstub .bind); forneça a imagem desempacotada 1.9.32.0.",
            "Found executable is packed (Steamstub .bind); please provide the unpacked 1.9.32.0 image.",
            "El ejecutable encontrado está empaquetado (Steamstub .bind); proporciona la imagen desempaquetada 1.9.32.0.",
            "Найденный исполняемый файл запакован (Steamstub .bind); предоставьте распакованный образ 1.9.32.0.");
        add("Nenhum executável .exe na pasta corresponde à imagem desempacotada 1.9.32.0 usada nesta recompilação (SHA-256).",
            "No .exe in the folder matches the unpacked 1.9.32.0 image used by this recompilation (SHA-256).",
            "Ningún ejecutable .exe en la carpeta coincide con la imagen desempaquetada 1.9.32.0 usada en esta recompilación (SHA-256).",
            "Ни один .exe в папке не соответствует распакованному образу 1.9.32.0 этой рекомпиляции (SHA-256).");
        add("Executável do Skyrim LE 1.9.32.0 desempacotado ausente na pasta selecionada.",
            "Unpacked Skyrim LE 1.9.32.0 executable is missing from the selected folder.",
            "Falta el ejecutable desempaquetado de Skyrim LE 1.9.32.0 en la carpeta seleccionada.",
            "Распакованный исполняемый файл Skyrim LE 1.9.32.0 отсутствует в выбранной папке.");
        add("▲ Ocultar Monitor Ao Vivo", "▲ Hide Live Monitor", "▲ Ocultar Monitor en Vivo", "▲ Скрыть живой монитор");
        add("▼ Ver Monitor Ao Vivo (Diagnóstico)", "▼ View Live Monitor (Diagnostics)", "▼ Ver Monitor en Vivo (Diagnóstico)", "▼ Открыть живой монитор (Диагностика)");
        add("Info", "Info", "Info", "Инфо");
        add("Informações & Licença", "Information & License", "Información y Licencia", "Информация и лицензия");
        add("Criado por ViiVERD3", "Created by ViiVERD3", "Creado por ViiVERD3", "Создано ViiVERD3");
        add("Licença", "License", "Licencia", "Лицензия");
        add("Aviso Legal", "Legal Notice", "Aviso Legal", "Правовая информация");
        add("Abrir GitHub", "Open GitHub", "Abrir GitHub", "Открыть GitHub");
        add("Este projeto (SKYRECOM LE, MALVYR 9 e MALVYR Texture Engine) é software livre distribuído sob a licença GNU General Public License v3.0 (GPLv3). O código original pode ser estudado, modificado e redistribuído nos termos da GPLv3, preservando os avisos de licença e os créditos dos componentes de código aberto utilizados.",
            "This project (SKYRECOM LE, MALVYR 9, and MALVYR Texture Engine) is free software distributed under the GNU General Public License v3.0 (GPLv3). The original source code may be studied, modified, and redistributed under the terms of GPLv3, preserving license notices and credits for all open-source components used.",
            "Este proyecto (SKYRECOM LE, MALVYR 9 y MALVYR Texture Engine) es software libre distribuido bajo la licencia GNU General Public License v3.0 (GPLv3). El código original puede estudiarse, modificarse y redistribuirse bajo los términos de la GPLv3, conservando los avisos de licencia y créditos de los componentes open-source utilizados.",
            "Этот проект (SKYRECOM LE, MALVYR 9 и MALVYR Texture Engine) является свободным программным обеспечением и распространяется под лицензией GNU General Public License v3.0 (GPLv3). Исходный код можно изучать, изменять и распространять на условиях GPLv3 с сохранением уведомлений о лицензии и упоминания всех используемых open-source компонентов.");
        add("Componentes Open-Source de Terceiros (Sem Afiliação)",
            "Third-Party Open-Source Components (No Affiliation)",
            "Componentes Open-Source de Terceros (Sin Afiliación)",
            "Сторонние Open-Source компоненты (без аффилированности)");
        add("Os projetos abaixo são obras independentes de seus respectivos autores, usados apenas conforme suas licenças open-source — seus autores não participaram, não patrocinam e não endossam o SKYRECOM LE:\n\n"
            + "• PCRecomp (sp00nz — MIT; blast/zlib por Mark Adler)\n"
            + "• SDL3 (Sam Lantinga e contribuidores — zlib)\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & FNA-XNA — zlib)\n"
            + "• FFmpeg (LGPLv2.1+)\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws — BSD-2-Clause)\n"
            + "• libarchive (BSD-2-Clause), XZ Utils / liblzma (0BSD) & zlib (zlib)\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — MIT)\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz e contribuidores — GNU GPLv3)\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0)\n"
            + "• Microsoft STL (Apache-2.0 LLVM Exception — runtime C++ msvcp140 open-source)\n"
            + "• Android NDK libc++_shared (Apache-2.0 LLVM Exception) & Vulkan/SPIRV-Headers (Khronos — Apache-2.0 / MIT)",
            "The projects below are independent works by their respective authors, used solely under their open-source licenses — their authors did not participate in, sponsor, or endorse SKYRECOM LE:\n\n"
            + "• PCRecomp (sp00nz — MIT; blast/zlib by Mark Adler)\n"
            + "• SDL3 (Sam Lantinga and contributors — zlib)\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & FNA-XNA — zlib)\n"
            + "• FFmpeg (LGPLv2.1+)\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws — BSD-2-Clause)\n"
            + "• libarchive (BSD-2-Clause), XZ Utils / liblzma (0BSD) & zlib (zlib)\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — MIT)\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz and contributors — GNU GPLv3)\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0)\n"
            + "• Microsoft STL (Apache-2.0 LLVM Exception — open-source msvcp140 C++ runtime)\n"
            + "• Android NDK libc++_shared (Apache-2.0 LLVM Exception) & Vulkan/SPIRV-Headers (Khronos — Apache-2.0 / MIT)",
            "Los proyectos siguientes son obras independientes de sus respectivos autores, utilizados únicamente conforme a sus licencias open-source — sus autores no participaron, no patrocinan ni respaldan a SKYRECOM LE:\n\n"
            + "• PCRecomp (sp00nz — MIT; blast/zlib de Mark Adler)\n"
            + "• SDL3 (Sam Lantinga y colaboradores — zlib)\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & FNA-XNA — zlib)\n"
            + "• FFmpeg (LGPLv2.1+)\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws — BSD-2-Clause)\n"
            + "• libarchive (BSD-2-Clause), XZ Utils / liblzma (0BSD) & zlib (zlib)\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — MIT)\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz y colaboradores — GNU GPLv3)\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0)\n"
            + "• Microsoft STL (Apache-2.0 LLVM Exception — runtime C++ msvcp140 open-source)\n"
            + "• Android NDK libc++_shared (Apache-2.0 LLVM Exception) & Vulkan/SPIRV-Headers (Khronos — Apache-2.0 / MIT)",
            "Указанные ниже проекты являются независимыми разработками их авторов и используются исключительно в рамках их open-source лицензий — их авторы не участвовали в разработке, не спонсируют и не одобряют SKYRECOM LE:\n\n"
            + "• PCRecomp (sp00nz — MIT; blast/zlib от Марка Адлера)\n"
            + "• SDL3 (Сэм Лантинга и участники — zlib)\n"
            + "• FAudio (Итан Ли, Луиджи Ауриемма и FNA-XNA — zlib)\n"
            + "• FFmpeg (LGPLv2.1+)\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws — BSD-2-Clause)\n"
            + "• libarchive (BSD-2-Clause), XZ Utils / liblzma (0BSD) и zlib (zlib)\n"
            + "• Zydis (Zyantific / Флориан Бернд и Йоэль Хёнер — MIT)\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz и участники — GNU GPLv3)\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0)\n"
            + "• Microsoft STL (Apache-2.0 LLVM Exception — open-source C++ runtime msvcp140)\n"
            + "• Android NDK libc++_shared (Apache-2.0 LLVM Exception) и Vulkan/SPIRV-Headers (Khronos — Apache-2.0 / MIT)");
        add("Projeto independente, comunitário e sem fins comerciais. Este aplicativo NÃO inclui, NÃO embute e NÃO distribui nenhum arquivo, executável, textura, som ou dado original de The Elder Scrolls V: Skyrim — o usuário deve fornecer sua própria cópia legítima do jogo.\n\nThe Elder Scrolls V: Skyrim, Bethesda e demais marcas citadas pertencem à Bethesda Softworks LLC / ZeniMax Media Inc. Sem afiliação, patrocínio ou endosso oficial.",
            "Independent, community-driven, non-commercial project. This application does NOT include, embed, or distribute any original files, executables, textures, audio, or data from The Elder Scrolls V: Skyrim — the user must provide their own legally owned copy of the game.\n\nThe Elder Scrolls V: Skyrim, Bethesda, and all related trademarks belong to Bethesda Softworks LLC / ZeniMax Media Inc. No official affiliation, sponsorship, or endorsement.",
            "Proyecto independiente, comunitario y sin fines comerciales. Esta aplicación NO incluye, NO integra y NO distribuye ningún archivo, ejecutable, textura, sonido o dato original de The Elder Scrolls V: Skyrim — el usuario debe aportar su propia copia legítima del juego.\n\nThe Elder Scrolls V: Skyrim, Bethesda y demás marcas citadas pertenecen a Bethesda Softworks LLC / ZeniMax Media Inc. Sin afiliación, patrocinio ni respaldo oficial.",
            "Независимый некоммерческий проект сообщества. Это приложение НЕ включает, НЕ встраивает и НЕ распространяет никаких оригинальных файлов, исполняемых файлов, текстур, звуков или данных The Elder Scrolls V: Skyrim — пользователь должен предоставить собственную лицензионную копию игры.\n\nThe Elder Scrolls V: Skyrim, Bethesda и все упомянутые торговые марки принадлежат Bethesda Softworks LLC / ZeniMax Media Inc. Проект не аффилирован с ними и не имеет официального одобрения.");

        /* ==================== LOAD / MODS / FOMOD ==================== */
        add("CARREGAR JOGO", "LOAD GAME", "CARGAR PARTIDA", "ЗАГРУЗИТЬ ИГРУ");
        add("Multiseleção", "Multi-Select", "Multiselección", "Мультивыбор");
        add("✓ Multiseleção Ativa", "✓ Multi-Select On", "✓ Multiselección Activa", "✓ Мультивыбор вкл.");
        add("Sair Multiseleção", "Exit Multi-Select", "Salir Multiselección", "Выйти из мультивыбора");
        add("Excluir Selecionados", "Delete Selected", "Eliminar Seleccionados", "Удалить выбранные");
        add("Carregar Save", "Load Save", "Cargar Partida", "Загрузить сохранение");
        add("Nenhum save encontrado.", "No saves found.", "No se encontraron partidas.", "Сохранения не найдены.");
        add("Conteúdo Ausente no Save", "Missing Content in Save", "Contenido Faltante en la Partida", "Отсутствующий контент в сохранении");
        add("Este save depende de mods/DLCs que não estão ativos no momento:\n\n",
            "This save depends on mods/DLCs that are not currently active:\n\n",
            "Esta partida depende de mods/DLCs que no están activos actualmente:\n\n",
            "Это сохранение зависит от модов/DLC, которые сейчас не активны:\n\n");
        add("Alguns objetos ou progressos podem não estar disponíveis. Deseja carregar mesmo assim?",
            "Some items or progress may be unavailable. Do you want to load anyway?",
            "Algunos objetos o progresos pueden no estar disponibles. ¿Deseas cargar de todos modos?",
            "Некоторые предметы или прогресс могут быть недоступны. Загрузить всё равно?");
        add("Carregar Mesmo Assim", "Load Anyway", "Cargar de Todos Modos", "Загрузить всё равно");
        add("GERENCIADOR DE MODS", "MOD MANAGER", "GESTOR DE MODS", "МЕНЕДЖЕР МОДОВ");
        add("MODS INSTALADOS", "INSTALLED MODS", "MODS INSTALADOS", "УСТАНОВЛЕННЫЕ МОДЫ");
        add("ORDEM DE CARGA (PLUGINS)", "LOAD ORDER (PLUGINS)", "ORDEN DE CARGA (PLUGINS)", "ПОРЯДОК ЗАГРУЗКИ (ПЛАГИНЫ)");
        add("+ Instalar Mod (ZIP/7z/RAR)", "+ Install Mod (ZIP/7z/RAR)", "+ Instalar Mod (ZIP/7z/RAR)", "+ Установить мод (ZIP/7z/RAR)");
        add("Aplicar Mods", "Apply Mods", "Aplicar Mods", "Применить моды");
        add("SKSE ENCONTRADO", "SKSE FOUND", "SKSE ENCONTRADO", "SKSE НАЙДЕН");
        add("SKSE NÃO ENCONTRADO", "SKSE NOT FOUND", "SKSE NO ENCONTRADO", "SKSE НЕ НАЙДЕН");
        add("Configurações salvas!", "Settings saved!", "¡Configuración guardada!", "Настройки сохранены!");
        add("Opções restauradas para o padrão (toque em Salvar para gravar).", "Options reset to defaults (tap Save to apply).", "Opciones restauradas por defecto (toca Guardar para aplicar).", "Настройки сброшены по умолчанию (нажмите Сохранить).");
        add("Opções restauradas para o preset ", "Options reset to preset ", "Opciones restauradas al preajuste ", "Настройки сброшены на пресет ");
        add(" (toque em Salvar para gravar).", " (tap Save to apply).", " (toca Guardar para aplicar).", " (нажмите Сохранить для записи).");
        add("Preset ", "Preset ", "Preajuste ", "Пресет ");
        add(" aplicado (", " applied (", " aplicado (", " применён (");
        add("Analisando arquivo de mod (.zip/.7z/.rar)...", "Analyzing mod archive (.zip/.7z/.rar)...", "Analizando archivo de mod (.zip/.7z/.rar)...", "Анализ архива мода (.zip/.7z/.rar)...");
        add("Instalar Mod (Skyrim LE)", "Install Mod (Skyrim LE)", "Instalar Mod (Skyrim LE)", "Установить мод (Skyrim LE)");
        add("Nome: ", "Name: ", "Nombre: ", "Название: ");
        add("Arquivos detectados para Data/: ", "Detected files for Data/: ", "Archivos detectados para Data/: ", "Найдено файлов для Data/: ");
        add("Formato: ", "Format: ", "Formato: ", "Формат: ");
        add("Erro ao Ler Mod", "Error Reading Mod", "Error al Leer Mod", "Ошибка чтения мода");
        add("Falha na Instalação", "Installation Failed", "Error de Instalación", "Ошибка установки");
        add("Aplicando mods na pasta Data/...", "Applying mods to Data/...", "Aplicando mods en Data/...", "Применение модов в папку Data/...");
        add("Mod instalado: ", "Mod installed: ", "Mod instalado: ", "Мод установлен: ");
        add("Mod removido: ", "Mod removed: ", "Mod eliminado: ", "Мод удалён: ");
        add("Desinstalar Mod", "Uninstall Mod", "Desinstalar Mod", "Удалить мод");
        add("Remover '", "Remove '", "Eliminar '", "Удалить «");
        add("' e restaurar eventuais arquivos vanilla?", "' and restore any vanilla files?", "' y restaurar posibles archivos originales?", "» и восстановить исходные файлы игры?");
        add("Removendo '", "Removing '", "Eliminando '", "Удаление «");
        add("Removendo ", "Removing ", "Eliminando ", "Удаление ");
        add(" mod(s)...", " mod(s)...", " mod(s)...", " мод(ов)...");
        add("Excluir Mods Selecionados", "Delete Selected Mods", "Eliminar Mods Seleccionados", "Удалить выбранные моды");
        add("Remover permanentemente ", "Permanently remove ", "Eliminar permanentemente ", "Удалить навсегда ");
        add(" mod(s) selecionado(s) e restaurar eventuais arquivos vanilla?",
            " selected mod(s) and restore any vanilla files?",
            " mod(s) seleccionado(s) y restaurar posibles archivos originales?",
            " выбранных мод(ов) и восстановить исходные файлы игры?");
        add("mod(s) removido(s).", "mod(s) removed.", "mod(s) eliminado(s).", "мод(ов) удалено.");
        add("Os mods selecionados já estavam desativados.", "Selected mods were already disabled.", "Los mods seleccionados ya estaban desactivados.", "Выбранные моды уже были отключены.");
        add("Erro ao remover: ", "Error removing: ", "Error al eliminar: ", "Ошибка удаления: ");
        add("Erro ao salvar plugins: ", "Error saving plugins: ", "Error al guardar plugins: ", "Ошибка сохранения плагинов: ");
        add("Nenhum plugin (.esm/.esp) encontrado na pasta Data/.", "No plugin (.esm/.esp) found in Data/.", "No se encontró ningún plugin (.esm/.esp) en Data/.", "Плагины (.esm/.esp) не найдены в папке Data/.");
        add("Conflito — Arquivo por Arquivo", "Conflict — File by File", "Conflicto — Archivo por Archivo", "Конфликт — по файлам");
        add("Arquivo por Arquivo", "File by File", "Archivo por Archivo", "По одному файлу");
        add("Escolha como resolver os arquivos conflitantes:", "Choose how to resolve conflicting files:", "Elige cómo resolver los archivos en conflicto:", "Выберите способ разрешения конфликтов файлов:");
        add("Arquivo ", "File ", "Archivo ", "Файл ");
        add("Caminho: ", "Path: ", "Ruta: ", "Путь: ");
        add("Novo mod: ", "New mod: ", "Nuevo mod: ", "Новый мод: ");
        add("Nenhum arquivo restante para instalar (todos os conflitos foram mantidos).",
            "No files remaining to install (all conflicts were kept).",
            "No quedan archivos por instalar (se conservaron todos los conflictos).",
            "Нет файлов для установки (все конфликтующие файлы оставлены без изменений).");
        add("Selecione primeiro a pasta do Skyrim.", "Select the Skyrim folder first.", "Selecciona primero la carpeta de Skyrim.", "Сначала выберите папку Skyrim.");
        add("Recomendado", "Recommended", "Recomendado", "Рекомендуется");
        add("Obrigatório", "Required", "Obligatorio", "Обязательно");
        add("Indisponível", "Unavailable", "No disponible", "Недоступно");
        add("Sem descrição adicional.", "No additional description.", "Sin descripción adicional.", "Дополнительное описание отсутствует.");
        add("Selecione exatamente 1 opção em: ", "Select exactly 1 option in: ", "Selecciona exactamente 1 opción en: ", "Выберите ровно 1 вариант в: ");
        add("Selecione ao menos 1 opção em: ", "Select at least 1 option in: ", "Selecciona al menos 1 opción en: ", "Выберите хотя бы 1 вариант в: ");
        add("Escolha 1", "Choose 1", "Elige 1", "Выберите 1");
        add("Opcional (máx. 1)", "Optional (max 1)", "Opcional (máx. 1)", "Необязательно (макс. 1)");
        add("Mínimo 1", "At least 1", "Mínimo 1", "Минимум 1");
        add("Todos obrigatórios", "All required", "Todos obligatorios", "Все обязательны");
        add("Múltipla escolha", "Multiple choice", "Selección múltiple", "Множественный выбор");

        /* ==================== CONTROL CUSTOMIZER & MAP TOUCH ==================== */
        add("Toque ou arraste", "Tap or drag", "Toca o arrastra", "Нажмите или перетащите");
        add("+ TECLA", "+ KEY", "+ TECLA", "+ КНОПКА");
        add("Adicionar Tecla", "Add Control", "Añadir Tecla", "Добавить кнопку");
        add("Aba restaurada para o padrão: ", "Tab reset to default: ", "Pestaña restaurada por defecto: ", "Вкладка сброшена по умолчанию: ");
        add("Layout salvo com sucesso!", "Layout saved successfully!", "¡Diseño guardado con éxito!", "Раскладка успешно сохранена!");
        add("Linkar LT + RT (Deslizar / Escudada)", "Link LT + RT (Slide / Shield Bash)", "Vincular LT + RT (Deslizar / Golpe Escudo)", "Связать LT + RT (Свайп / Удар щитом)");
        add("Visível", "Visible", "Visible", "Видимый");
        add("← Lado", "← Side", "← Lado", "← Сторона");
        add("Lado →", "Side →", "Lado →", "Сторона →");
        add("⇄ Lado", "⇄ Side", "⇄ Lado", "⇄ Сторона");
        add("⧉ Duplicar", "⧉ Duplicate", "⧉ Duplicar", "⧉ Дублировать");
        add("✕ Remover", "✕ Remove", "✕ Eliminar", "✕ Удалить");
        add("Escala", "Scale", "Escala", "Масштаб");
        add("Opacidade", "Opacity", "Opacidad", "Прозрачность");
        add("Tema / Formato", "Theme / Shape", "Tema / Formato", "Тема / Форма");
        add("Símbolo", "Symbol", "Símbolo", "Символ");
        add("Rúnico", "Runic", "Rúnico", "Рунический");
        add("Rotação", "Rotation", "Rotación", "Поворот");
        add("Sensibilidade", "Sensitivity", "Sensibilidad", "Чувствительность");
        add("Alt 1", "Alt 1", "Alt 1", "Альт 1");
        add("Alt 2", "Alt 2", "Alt 2", "Альт 2");
        add("Alt 3", "Alt 3", "Alt 3", "Альт 3");
        add("Bússola", "Compass", "Brújula", "Компас");
        add("Gamepad", "Gamepad", "Gamepad", "Геймпад");
        add("Teclado", "Keyboard", "Teclado", "Клавиатура");
        add("Inventário", "Inventory", "Inventario", "Инвентарь");
        add("★ Disco Giratório — Gazua (Exclusivo Lockpick)", "★ Rotary Dial — Lockpick (Lockpick Exclusive)", "★ Dial Giratorio — Ganzúa (Exclusivo Lockpick)", "★ Поворотный диск — Отмычка (Только взлом)");
        add("★ Roda da Fechadura — Trava (Exclusivo Lockpick)", "★ Lock Cylinder Wheel (Lockpick Exclusive)", "★ Rueda de Cerradura — Cilindro (Exclusivo Lockpick)", "★ Колесо замка — Поворот (Только взлом)");
        add("Disco Giratório (Gazua)", "Rotary Dial (Lockpick)", "Dial Giratorio (Ganzúa)", "Диск отмычки");
        add("Roda da Fechadura (Trava)", "Lock Cylinder Wheel", "Rueda de Cerradura", "Колесо замка");
        add("CÂMERA FPS: ON", "FPS CAMERA: ON", "CÁMARA FPS: ON", "FPS-КАМЕРА: ВКЛ");
        add("CÂMERA FPS: OFF", "FPS CAMERA: OFF", "CÁMARA FPS: OFF", "FPS-КАМЕРА: ВЫКЛ");
        add("CÂMERA NA TELA: ON", "SCREEN CAMERA: ON", "CÁMARA EN PANTALLA: ON", "КАМЕРА НА ЭКРАНЕ: ВКЛ");
        add("CÂMERA NA TELA: OFF", "SCREEN CAMERA: OFF", "CÁMARA EN PANTALLA: OFF", "КАМЕРА НА ЭКРАНЕ: ВЫКЛ");
        add("Câmera na Tela", "Screen Camera", "Cámara en Pantalla", "Камера на экране");
        add("Câmera na Tela (Mouse)", "Screen Camera (Mouse)", "Cámara en Pantalla (Ratón)", "Камера на экране (Мышь)");
        add("Controla a câmera arrastando na tela como mouse direto (sem seta, precisão 1:1 lado a lado com os botões virtuais)",
            "Controls camera by dragging on screen as direct mouse look (no cursor arrow, 1:1 precision side-by-side with virtual buttons)",
            "Controla la cámara arrastrando en la pantalla como ratón directo (sin puntero, precisión 1:1 junto a los botones virtuales)",
            "Управляет камерой движением пальца по экрану как мышью (без курсора, точность 1:1 рядом с кнопками)");
        add("Arraste o dedo na tela para mover a mira (independente do analógico direito)",
            "Drag finger on screen to move aim (independent from right analog)",
            "Arrastra el dedo en pantalla para mover la mira (independiente del analógico derecho)",
            "Водите пальцем по экрану для обзора (независимо от правого стика)");
        add("Sensibilidade da Câmera na Tela", "Screen Camera Sensitivity", "Sensibilidad de Cámara en Pantalla", "Чувствительность камеры на экране");
        add("Ajusta a velocidade de rotação da câmera por mouse no toque (0.20x a 4.00x)",
            "Adjusts touch mouse-look rotation speed (0.20x to 4.00x)",
            "Ajusta la velocidad de giro de la cámara táctil tipo ratón (0.20x a 4.00x)",
            "Настраивает скорость поворота сенсорной камеры (от 0.20x до 4.00x)");
        add("Aceleração da Câmera na Tela", "Screen Camera Acceleration", "Aceleración de Cámara en Pantalla", "Ускорение камеры на экране");
        add("0% = linear 1:1 (máxima precisão). Aumente para girar mais rápido em movimentos velozes do dedo",
            "0% = linear 1:1 (maximum precision). Increase to turn faster on quick finger flicks",
            "0% = lineal 1:1 (máxima precisión). Aumenta para girar más rápido en movimientos veloces",
            "0% = линейно 1:1 (максимальная точность). Увеличьте для более быстрых резких поворотов");
        add("SENSIBILIDADE CÂMERA NA TELA", "SCREEN CAMERA SENSITIVITY", "SENSIBILIDAD CÁMARA EN PANTALLA", "ЧУВСТВИТЕЛЬНОСТЬ КАМЕРЫ");
        add("ACELERAÇÃO DA CÂMERA (MOUSE)", "CAMERA ACCELERATION (MOUSE)", "ACELERACIÓN DE CÁMARA (RATÓN)", "УСКОРЕНИЕ КАМЕРЫ (МЫШЬ)");
        add("Modo Mouse direto sem seta na tela (precisão 1:1 lado a lado com os botões virtuais).",
            "Direct Mouse mode without cursor arrow (1:1 precision side-by-side with virtual buttons).",
            "Modo Ratón directo sin puntero en pantalla (precisión 1:1 junto a los botones virtuales).",
            "Прямой режим мыши без курсора (точность 1:1 рядом с экранными кнопками).");
        add("Analógico direito oculto. Arraste o dedo na tela livre para girar a câmera (sensibilidade própria).",
            "Right analog hidden. Drag open screen to rotate camera (dedicated sensitivity).",
            "Analógico derecho oculto. Arrastra en la pantalla libre para girar la cámara (sensibilidad propia).",
            "Правый стик скрыт. Водите по свободной части экрана для поворота камеры.");
        add("MAPEADOR DE BOTÕES (XBOX / PS4 / SWITCH / GENÉRICO)",
            "BUTTON MAPPER (XBOX / PS4 / SWITCH / GENERIC)",
            "MAPEADOR DE BOTONES (XBOX / PS4 / SWITCH / GENÉRICO)",
            "НАЗНАЧЕНИЕ КНОПОК (XBOX / PS4 / SWITCH / ОБЫЧНЫЙ)");
        add("Inverter A↔B / X↔Y", "Swap A↔B / X↔Y", "Invertir A↔B / X↔Y", "Поменять A↔B / X↔Y");
        add("Pressione...", "Press...", "Presiona...", "Нажмите...");
        add("Botões A↔B e X↔Y invertidos!", "A↔B and X↔Y buttons swapped!", "¡Botones A↔B y X↔Y invertidos!", "Кнопки A↔B и X↔Y поменяны местами!");
        add("Mapeamento restaurado para padrão Xbox!", "Mapping reset to Xbox default!", "¡Mapeo restaurado a Xbox por defecto!", "Раскладка сброшена на стандарт Xbox!");
        add("Lado Esq.", "Left Side", "Lado Izq.", "Левая стор.");
        add("Lado Dir.", "Right Side", "Lado Der.", "Правая стор.");
        add("Câmera por toque na tela (FPS)", "Screen touch camera (FPS)", "Cámara táctil en pantalla (FPS)", "Сенсорная камера (FPS)");
        add("Analógico direito invisível. Arraste na tela livre para girar a câmera (estilo FPS mobile).", "Right analog hidden. Drag open screen to rotate camera (mobile FPS style).", "Analógico derecho oculto. Arrastra en la pantalla libre para girar la cámara (estilo FPS móvil).", "Правый стик скрыт. Водите по экрану для поворота камеры (как в мобильных шутерах).");
        add("Ative para ocultar o analógico direito e girar a câmera deslizando o dedo na tela.", "Enable to hide right analog and rotate camera by sliding on screen.", "Activa para ocultar el analógico derecho y girar la cámara deslizando el dedo.", "Включите, чтобы скрыть правый стик и вращать камеру свайпами по экрану.");
        add("Visível na tela", "Visible on screen", "Visible en pantalla", "Видимый на экране");
        add("ESCALA", "SCALE", "ESCALA", "МАСШТАБ");
        add("OPACIDADE", "OPACITY", "OPACIDAD", "ПРОЗРАЧНОСТЬ");
        add("COR DO BOTÃO", "BUTTON COLOR", "COLOR DEL BOTÓN", "ЦВЕТ КНОПКИ");
        add("FORMATO", "SHAPE", "FORMATO", "ФОРМА");
        add("ESTILO DO ANALÓGICO", "ANALOG STYLE", "ESTILO DEL ANALÓGICO", "СТИЛЬ СТИКА");
        add("ESTILO DO SÍMBOLO", "SYMBOL STYLE", "ESTILO DEL SÍMBOLO", "СТИЛЬ СИМВОЛА");
        add("ROTAÇÃO", "ROTATION", "ROTACIÓN", "ПОВОРОТ");
        add("SENSIBILIDADE", "SENSITIVITY", "SENSIBILIDAD", "ЧУВСТВИТЕЛЬНОСТЬ");
        add("Redondo", "Round", "Redondo", "Круглый");
        add("Quadrado", "Square", "Cuadrado", "Квадрат");
        add("Quadrado / Ret.", "Square / Rect.", "Cuadrado / Rect.", "Квадрат / Прям.");
        add("Minimalista", "Minimalist", "Minimalista", "Минимализм");
        add("Bússola Rúnica", "Runic Compass", "Brújula Rúnica", "Рунический компас");
        add("Runa Nórdica", "Nordic Rune", "Runa Nórdica", "Нордская руна");
        add("Letra Rúnica", "Runic Letter", "Letra Rúnica", "Руническая буква");
        add("Ação Skyrim", "Skyrim Action", "Acción Skyrim", "Действие Skyrim");
        add("Ilustrado Skyrim", "Skyrim Illustrated", "Ilustrado Skyrim", "Иллюстрация Skyrim");
        add("Daédrico Dark", "Daedric Dark", "Daédrico Dark", "Даэдрик Dark");
        add("Controles restaurados para o padrão!", "Controls reset to defaults!", "¡Controles restaurados por defecto!", "Управление сброшено по умолчанию!");
        add("Layout de controles salvo!", "Controls layout saved!", "¡Diseño de controles guardado!", "Раскладка управления сохранена!");

        /* Gamepad & keyboard element names */
        add("Analógico Esq.", "Left Analog", "Analógico Izq.", "Левый стик");
        add("Analógico Dir.", "Right Analog", "Analógico Der.", "Правый стик");
        add("D-Pad (Setas)", "D-Pad (Arrows)", "D-Pad (Flechas)", "Крестовина (D-Pad)");
        add("Botão A", "Button A", "Botón A", "Кнопка A");
        add("Botão B", "Button B", "Botón B", "Кнопка B");
        add("Botão X", "Button X", "Botón X", "Кнопка X");
        add("Botão Y", "Button Y", "Botón Y", "Кнопка Y");
        add("Botão LB", "Button LB", "Botón LB", "Кнопка LB");
        add("Botão RB", "Button RB", "Botón RB", "Кнопка RB");
        add("Gatilho LT", "Trigger LT", "Gatillo LT", "Курок LT");
        add("Gatilho RT", "Trigger RT", "Gatillo RT", "Курок RT");
        add("Gatilho LT+RT", "Trigger LT+RT (Both)", "Gatillo LT+RT (Ambos)", "Курки LT+RT (Оба)");
        add("Botão L3", "Button L3", "Botón L3", "Кнопка L3");
        add("Botão R3", "Button R3", "Botón R3", "Кнопка R3");
        add("Botão Start", "Start Button", "Botón Start", "Кнопка Start");
        add("Botão Select", "Select Button", "Botón Select", "Кнопка Select");
        add("Console (~)", "Console (~)", "Consola (~)", "Консоль (~)");
        add("Inventário (I)", "Inventory (I)", "Inventario (I)", "Инвентарь (I)");
        add("Mapa (M)", "Map (M)", "Mapa (M)", "Карта (M)");
        add("Diário / Journal (J)", "Journal (J)", "Diario / Journal (J)", "Дневник (J)");
        add("Ativar (E)", "Activate (E)", "Activar (E)", "Активировать (E)");
        add("Câmera (F)", "Camera (F)", "Cámara (F)", "Камера (F)");
        add("Pular (Espaço)", "Jump (Space)", "Saltar (Espacio)", "Прыжок (Пробел)");
        add("Menu / Voltar (Tab)", "Menu / Back (Tab)", "Menú / Volver (Tab)", "Меню / Назад (Tab)");
        add("Magia (P)", "Magic (P)", "Magia (P)", "Магия (P)");
        add("Favoritos (Q)", "Favorites (Q)", "Favoritos (Q)", "Избранное (Q)");
        add("QuickSave (F5)", "QuickSave (F5)", "Guardado Rápido (F5)", "Быстрое сохр. (F5)");
        add("QuickLoad (F9)", "QuickLoad (F9)", "Carga Rápida (F9)", "Быстрая загр. (F9)");
        add("Desembainhar (R)", "Sheathe / Ready (R)", "Desenvainar (R)", "Убрать/достать оружие (R)");
        add("Grito / Poder (Z)", "Shout / Power (Z)", "Grito / Poder (Z)", "Крик / Талант (Z)");
        add("Esperar (T)", "Wait (T)", "Esperar (T)", "Ждать (T)");
        add("Agachar (Ctrl)", "Sneak (Ctrl)", "Sigilo (Ctrl)", "Красться (Ctrl)");
        add("Correr (Alt)", "Sprint (Alt)", "Esprintar (Alt)", "Спринт (Alt)");
        add("Pausa (Esc)", "Pause (Esc)", "Pausa (Esc)", "Пауза (Esc)");
        add("Atalho 1", "Hotkey 1", "Atajo 1", "Быстрая клавиша 1");
        add("Atalho 2", "Hotkey 2", "Atajo 2", "Быстрая клавиша 2");
        add("Atalho 3", "Hotkey 3", "Atajo 3", "Быстрая клавиша 3");
        add("Atalho 4", "Hotkey 4", "Atajo 4", "Быстрая клавиша 4");
        add("Atalho 5", "Hotkey 5", "Atajo 5", "Быстрая клавиша 5");
        add("Atalho 6", "Hotkey 6", "Atajo 6", "Быстрая клавиша 6");
        add("Atalho 7", "Hotkey 7", "Atajo 7", "Быстрая клавиша 7");
        add("Atalho 8", "Hotkey 8", "Atajo 8", "Быстрая клавиша 8");
        add("Tecla B (Mod)", "Key B (Mod)", "Tecla B (Mod)", "Клавиша B (Мод)");
        add("Tecla G (Mod)", "Key G (Mod)", "Tecla G (Mod)", "Клавиша G (Мод)");
        add("Tecla H (Mod)", "Key H (Mod)", "Tecla H (Mod)", "Клавиша H (Мод)");
        add("Tecla K (Mod)", "Key K (Mod)", "Tecla K (Mod)", "Клавиша K (Мод)");
        add("Tecla O (Mod)", "Key O (Mod)", "Tecla O (Mod)", "Клавиша O (Мод)");
        add("Tecla U (Mod)", "Key U (Mod)", "Tecla U (Mod)", "Клавиша U (Мод)");
        add("Tecla V (Mod)", "Key V (Mod)", "Tecla V (Mod)", "Клавиша V (Мод)");

        /* Touch Map Overlay buttons */
        add("Localização Atual", "Current Location", "Ubicación Actual", "Текущее место");
        add("Mapa Local", "Local Map", "Mapa Local", "Локальная карта");
        add("Diário", "Journal", "Diario", "Дневник");
        add("Voltar", "Back", "Volver", "Назад");
        add("⌨ Teclado", "⌨ Keyboard", "⌨ Teclado", "⌨ Клавиатура");

        /* Extra labels & colors */
        add("Chuva", "Rain", "Lluvia", "Дождь");
        add("Neve", "Snow", "Nieve", "Снег");
        add("Verde Neon", "Neon Green", "Verde Neón", "Неоново-зелёный");
        add("Padrão", "Default", "Por defecto", "По умолчанию");
        add("Gelo Nórdico", "Nordic Ice", "Hielo Nórdico", "Нордический лёд");
        add("Ouro Dracônico", "Dragon Gold", "Oro Dragón", "Драконье золото");
        add("Carmesim", "Crimson", "Carmesí", "Багровый");
        add("Esmeralda", "Emerald", "Esmeralda", "Изумрудный");
        add("Roxo Arcano", "Arcane Purple", "Púrpura Arcano", "Магический фиолетовый");
        add("Rosa Nórdico", "Nordic Rose", "Rosa Nórdico", "Нордская роза");
        add("Bronze Dwemer", "Dwemer Bronze", "Bronce Dwemer", "Двемерская бронза");
        add("Aço Imperial", "Imperial Steel", "Acero Imperial", "Имперская сталь");
        add("CRÉDITOS", "CREDITS", "CRÉDITOS", "ТИТРЫ");
        add("CRÉDITOS — SKYRECOM LE", "CREDITS — SKYRECOM LE", "CRÉDITOS — SKYRECOM LE", "ТИТРЫ — SKYRECOM LE");
        add("AVISO LEGAL E PRIMEIRO ACESSO", "LEGAL NOTICE & FIRST RUN", "AVISO LEGAL Y PRIMER ACCESO", "ПРАВОВАЯ ИНФОРМАЦИЯ И ПЕРВЫЙ ЗАПУСК");
        add("CONFIGURAÇÃO INICIAL", "INITIAL SETUP", "CONFIGURACIÓN INICIAL", "ПЕРВОНАЧАЛЬНАЯ НАСТРОЙКА");
        add("AVISO — SUPORTE A MODS EXPERIMENTAL", "WARNING — EXPERIMENTAL MOD SUPPORT", "AVISO — SOPORTE DE MODS EXPERIMENTAL", "ВНИМАНИЕ — ЭКСПЕРИМЕНТАЛЬНАЯ ПОДДЕРЖКА МОДОВ");
        add("Entendi / Continuar", "Understood / Continue", "Entendido / Continuar", "Понятно / Продолжить");
        add("Conflito de Arquivos de Mod", "Mod File Conflict", "Conflicto de Archivos de Mod", "Конфликт файлов мода");
        add("Mods", "Mods", "Mods", "Моды");
        add("Plugins", "Plugins", "Plugins", "Плагины");
        add("Nenhum mod instalado.", "No mods installed.", "Ningún mod instalado.", "Моды не установлены.");
        add("Selecione uma pasta válida do Skyrim LE primeiro.", "Select a valid Skyrim LE folder first.", "Selecciona primero una carpeta válida de Skyrim LE.", "Сначала выберите корректную папку Skyrim LE.");
        add("Selecione a pasta do Skyrim LE em Geral antes de jogar.", "Select the Skyrim LE folder in General before playing.", "Selecciona la carpeta de Skyrim LE en General antes de jugar.", "Выберите папку Skyrim LE во вкладке Общие перед игрой.");
        add("Idioma do jogo atualizado no Skyrim.ini!", "Game language updated in Skyrim.ini!", "¡Idioma del juego actualizado en Skyrim.ini!", "Язык игры обновлён в Skyrim.ini!");
        add("Suavização de serrilhado rápida (pós-processamento nativo do Skyrim)",
            "Fast anti-aliasing (native Skyrim post-processing)",
            "Suavizado de bordes rápido (posprocesamiento nativo de Skyrim)",
            "Быстрое сглаживание (нативная постобработка Skyrim)");

        /* ==================== GPU PRESET SUMMARIES ==================== */
        add("900p • Médio • Sombra Médio • 16x AF • FXAA Off • Nitidez 40% • Frio",
            "900p • Medium • Shadow Medium • 16x AF • FXAA Off • Sharpness 40% • Cool",
            "900p • Medio • Sombra Medio • 16x AF • FXAA Off • Nitidez 40% • Frío",
            "900p • Средне • Тени Средне • 16x AF • FXAA Выкл • Резкость 40% • Холодный");
        add("720p • Médio • Sombra Baixo • 8x AF • FXAA Off • Nitidez 40% • Frio",
            "720p • Medium • Shadow Low • 8x AF • FXAA Off • Sharpness 40% • Cool",
            "720p • Medio • Sombra Bajo • 8x AF • FXAA Off • Nitidez 40% • Frío",
            "720p • Средне • Тени Низко • 8x AF • FXAA Выкл • Резкость 40% • Холодный");
        add("600p • Baixo–Médio • Sombra Baixo • 4x AF • FXAA Off • Nitidez 40% • Frio",
            "600p • Low–Medium • Shadow Low • 4x AF • FXAA Off • Sharpness 40% • Cool",
            "600p • Bajo–Medio • Sombra Bajo • 4x AF • FXAA Off • Nitidez 40% • Frío",
            "600p • Низко-средне • Тени Низко • 4x AF • FXAA Выкл • Резкость 40% • Холодный");
        add("540p • Baixo • Sombra Off • 2x AF • FXAA Off • Nitidez 40% • Frio",
            "540p • Low • Shadow Off • 2x AF • FXAA Off • Sharpness 40% • Cool",
            "540p • Bajo • Sombra Off • 2x AF • FXAA Off • Nitidez 40% • Frío",
            "540p • Низко • Тени Выкл • 2x AF • FXAA Выкл • Резкость 40% • Холодный");
        add("432p • Mínimo • Sem Sombra • AF Off • Textura 256 • Nitidez 40% • Frio",
            "432p • Minimum • No Shadows • AF Off • Texture 256 • Sharpness 40% • Cool",
            "432p • Mínimo • Sin Sombras • AF Off • Textura 256 • Nitidez 40% • Frío",
            "432p • Минимум • Без теней • AF Выкл • Текстуры 256 • Резкость 40% • Холодный");
        add("480p • Muito Baixo • Sombra Off • AF Off • FXAA Off • Nitidez 40% • Frio",
            "480p • Very Low • Shadow Off • AF Off • FXAA Off • Sharpness 40% • Cool",
            "480p • Muy Bajo • Sombra Off • AF Off • FXAA Off • Nitidez 40% • Frío",
            "480p • Очень низко • Тени Выкл • AF Выкл • FXAA Выкл • Резкость 40% • Холодный");

        /* ==================== ONBOARDING (TELA 1 & TELA 2) ==================== */
        add("Leia com atenção antes de prosseguir:",
            "Please read carefully before proceeding:",
            "Lee con atención antes de continuar:",
            "Внимательно прочтите перед продолжением:");
        add("Projeto de Recompilação Estática — Sem Arquivos do Jogo",
            "Static Recompilation Project — No Game Files Included",
            "Proyecto de Recompilación Estática — Sin Archivos del Juego",
            "Проект статической рекомпиляции — без файлов игры");
        add("O SKYRECOM LE é um projeto independente de recompilação estática e camada de compatibilidade. Este aplicativo NÃO contém, distribui, hospeda ou fornece nenhum arquivo original de The Elder Scrolls V: Skyrim (executáveis, arquivos .bsa, .esm, .esp, texturas, áudios ou vídeos Bink).",
            "SKYRECOM LE is an independent static recompilation and compatibility layer project. This application does NOT contain, distribute, host, or provide any original files from The Elder Scrolls V: Skyrim (executables, .bsa, .esm, .esp files, textures, audio, or Bink videos).",
            "SKYRECOM LE es un proyecto independiente de recompilación estática y capa de compatibilidad. Esta aplicación NO contiene, distribuye, aloja ni proporciona ningún archivo original de The Elder Scrolls V: Skyrim (ejecutables, archivos .bsa, .esm, .esp, texturas, audio o videos Bink).",
            "SKYRECOM LE — независимый проект статической рекомпиляции и слоя совместимости. Это приложение НЕ содержит, НЕ распространяет и НЕ предоставляет никаких оригинальных файлов The Elder Scrolls V: Skyrim (исполняемых файлов, .bsa, .esm, .esp, текстур, аудио или видео Bink).");
        add("Uso Exclusivo com Cópia Legítima",
            "Legitimate Copy Required",
            "Uso Exclusivo con Copia Legítima",
            "Требуется лицензионная копия");
        add("Para utilizar este launcher e executar o jogo, o usuário deve fornecer os arquivos de sua própria cópia legítima de The Elder Scrolls V: Skyrim Legendary Edition (PC/Steam), adquirida legalmente.",
            "To use this launcher and run the game, the user must provide the files from their own legally acquired copy of The Elder Scrolls V: Skyrim Legendary Edition (PC/Steam).",
            "Para utilizar este launcher y ejecutar el juego, el usuario debe proporcionar los archivos de su propia copia legítima de The Elder Scrolls V: Skyrim Legendary Edition (PC/Steam), adquirida legalmente.",
            "Для использования лаунчера и запуска игры пользователь должен предоставить файлы из собственной легально приобретённой копии The Elder Scrolls V: Skyrim Legendary Edition (PC/Steam).");
        add("Isenção de Afiliação",
            "No Affiliation Disclaimer",
            "Exención de Afiliación",
            "Отказ от аффилированности");
        add("Este projeto é independente e não oficial, não possuindo qualquer afiliação, patrocínio ou endosso da Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) ou da equipe do SKSE. Todas as marcas registradas, nomes e logotipos pertencem aos seus respectivos proprietários.",
            "This is an independent, unofficial project with no affiliation, sponsorship, or endorsement from Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam), or the SKSE team. All trademarks, names, and logos belong to their respective owners.",
            "Este es un proyecto independiente y no oficial, sin afiliación, patrocinio ni respaldo de Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) ni del equipo de SKSE. Todas las marcas registradas, nombres y logotipos pertenecen a sus respectivos propietarios.",
            "Это независимый неофициальный проект, не имеющий отношения, спонсорства или одобрения со стороны Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) или команды SKSE. Все товарные знаки и логотипы принадлежат их владельцам.");
        add("1. Pasta do Jogo (Skyrim Legendary Edition)",
            "1. Game Folder (Skyrim Legendary Edition)",
            "1. Carpeta del Juego (Skyrim Legendary Edition)",
            "1. Папка игры (Skyrim Legendary Edition)");
        add("Nenhuma pasta selecionada ainda.",
            "No folder selected yet.",
            "Ninguna carpeta seleccionada todavía.",
            "Папка ещё не выбрана.");
        add("⚠ ARQUIVOS PENDENTES",
            "⚠ MISSING FILES",
            "⚠ ARCHIVOS PENDIENTES",
            "⚠ НЕ ХВАТАЕТ ФАЙЛОВ");
        add("itens", "items", "elementos", "эл.");
        add("2. Idioma do Jogo", "2. Game Language", "2. Idioma del Juego", "2. Язык игры");
        add("GPU Detectada • Preset Automático:",
            "Detected GPU • Auto Preset:",
            "GPU Detectada • Preset Automático:",
            "Обнаружен GPU • Авто-пресет:");
        add("3. Escolha sua Meta de FPS",
            "3. Choose Your Target FPS",
            "3. Elige tu Meta de FPS",
            "3. Выберите целевой FPS");
        add("Mais tempo de bateria pra jogar e menor aquecimento",
            "Longer battery life and lower device heat",
            "Mayor duración de batería y menor calentamiento",
            "Дольше заряд батареи и меньше нагрев устройства");
        add("Bom equilíbrio entre fluidez e consumo de bateria",
            "Balanced smoothness and battery consumption",
            "Buen equilibrio entre fluidez y consumo de batería",
            "Хороший баланс плавности и расхода батареи");
        add("Melhor fluidez e resposta nos comandos",
            "Best smoothness and input responsiveness",
            "Mejor fluidez y respuesta en los controles",
            "Максимальная плавность и отзывчивость управления");

        /* ==================== CREDITS MODAL ==================== */
        add("Projeto & Desenvolvimento",
            "Project & Development",
            "Proyecto y Desarrollo",
            "Проект и разработка");
        add("• ViiVERD3 — Idealização, projeto SKYRECOM LE, recompilação estática, launcher Android, integração de runtime e interface touch (https://github.com/ViiVERD3-M1).\n"
            + "• Licença do projeto SKYRECOM LE: GNU General Public License v3.0 (GPLv3) — aplicável ao código original do projeto.",
            "• ViiVERD3 — Conception, SKYRECOM LE project, static recompilation, Android launcher, runtime integration, and touch interface (https://github.com/ViiVERD3-M1).\n"
            + "• SKYRECOM LE project license: GNU General Public License v3.0 (GPLv3) — applicable to the project's original code.",
            "• ViiVERD3 — Ideación, proyecto SKYRECOM LE, recompilación estática, launcher Android, integración del runtime e interfaz táctil (https://github.com/ViiVERD3-M1).\n"
            + "• Licencia del proyecto SKYRECOM LE: GNU General Public License v3.0 (GPLv3) — aplicable al código original del proyecto.",
            "• ViiVERD3 — Идея, проект SKYRECOM LE, статическая рекомпиляция, лаунчер Android, интеграция рантайма и сенсорный интерфейс (https://github.com/ViiVERD3-M1).\n"
            + "• Лицензия проекта SKYRECOM LE: GNU General Public License v3.0 (GPLv3) — распространяется на оригинальный код проекта.");
        add("Bibliotecas e Projetos Open-Source de Terceiros",
            "Third-Party Open-Source Libraries & Projects",
            "Bibliotecas y Proyectos Open-Source de Terceros",
            "Сторонние Open-Source библиотеки и проекты");
        add("Repositórios e Ferramentas de Estudo Técnico",
            "Technical Study Repositories & Tools",
            "Repositorios y Herramientas de Estudio Técnico",
            "Репозитории и инструменты исследования");
        add("Projeto independente e não oficial, sem afiliação com Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) ou equipe SKSE. Nenhum arquivo original de The Elder Scrolls V: Skyrim é distribuído neste aplicativo.",
            "Independent, unofficial project with no affiliation with Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam), or the SKSE team. No original files from The Elder Scrolls V: Skyrim are distributed in this application.",
            "Proyecto independiente y no oficial, sin afiliación con Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) ni el equipo de SKSE. Ningún archivo original de The Elder Scrolls V: Skyrim se distribuye en esta aplicación.",
            "Независимый неофициальный проект, не связанный с Bethesda Softworks LLC, ZeniMax Media Inc., Valve Corporation (Steam) или командой SKSE. Оригинальные файлы The Elder Scrolls V: Skyrim не распространяются в этом приложении.");

        /* ==================== LOAD & SAVE IMPORT ==================== */
        add("CARREGAR JOGO (LOAD)", "LOAD GAME", "CARGAR PARTIDA (LOAD)", "ЗАГРУЗИТЬ ИГРУ");
        add("Importar Save", "Import Save", "Importar Partida", "Импорт сохр.");
        add("Saves", "Saves", "Partidas", "Сохранения");
        add("Selecione a pasta do Skyrim LE em OPÇÕES -> Geral para listar seus saves.",
            "Select your Skyrim LE folder in OPTIONS -> General to list your saves.",
            "Selecciona la carpeta de Skyrim LE en OPCIONES -> General para ver tus partidas.",
            "Выберите папку Skyrim LE в НАСТРОЙКИ -> Общие, чтобы увидеть сохранения.");
        add("Nenhum save (.ess) encontrado em SKYRECOM/Documents/Skyrim/Saves.",
            "No save (.ess) found in SKYRECOM/Documents/Skyrim/Saves.",
            "No se encontró ninguna partida (.ess) en SKYRECOM/Documents/Skyrim/Saves.",
            "Сохранения (.ess) не найдены в SKYRECOM/Documents/Skyrim/Saves.");
        add("Excluir Save(s)", "Delete Save(s)", "Eliminar Partida(s)", "Удалить сохранения");
        add("Excluir permanentemente o save", "Permanently delete save", "Eliminar permanentemente la partida", "Удалить навсегда сохранение");
        add("Excluir permanentemente", "Permanently delete", "Eliminar permanentemente", "Удалить навсегда");
        add("saves selecionados?", "selected saves?", "partidas seleccionadas?", "выбранных сохранений?");
        add("save(s) excluído(s).", "save(s) deleted.", "partida(s) eliminada(s).", "сохранений удалено.");
        add("save(s) importado(s) com sucesso!", "save(s) imported successfully!", "partida(s) importada(s) con éxito!", "сохранений успешно импортировано!");
        add("co-save(s) SKSE importado(s)!", "SKSE co-save(s) imported!", "co-save(s) SKSE importado(s)!", "ко-сохранений SKSE импортировано!");
        add("ignorado(s)", "skipped", "omitido(s)", "пропущено");
        add("Nenhum arquivo de save válido (.ess / .skse) encontrado.",
            "No valid save file (.ess / .skse) found.",
            "No se encontró ningún archivo de partida válido (.ess / .skse).",
            "Корректные файлы сохранений (.ess / .skse) не найдены.");

        /* ==================== MODS WARNING, CONFLICTS & STATUS ==================== */
        add("O Gerenciador de Mods e o suporte a modificações no SKYRECOM LE ainda estão em fase experimental.\n\n"
            + "Alguns mods, scripts ou combinações de plugins podem apresentar instabilidade, problemas visuais ou fechamentos inesperados durante o jogo.\n\n"
            + "Recomenda-se testar poucos mods por vez e manter uma cópia de segurança dos seus saves antes de aplicar grandes alterações.",
            "The Mod Manager and modding support in SKYRECOM LE are still experimental.\n\n"
            + "Some mods, scripts, or plugin combinations may cause instability, visual glitches, or unexpected crashes during gameplay.\n\n"
            + "We recommend testing a few mods at a time and keeping a backup of your saves before making major changes.",
            "El Gestor de Mods y el soporte de modificaciones en SKYRECOM LE aún están en fase experimental.\n\n"
            + "Algunos mods, scripts o combinaciones de plugins pueden causar inestabilidad, fallos visuales o cierres inesperados durante el juego.\n\n"
            + "Se recomienda probar pocos mods a la vez y mantener una copia de seguridad de tus partidas antes de aplicar grandes cambios.",
            "Менеджер модов и поддержка модификаций в SKYRECOM LE всё ещё находятся на экспериментальной стадии.\n\n"
            + "Некоторые моды, скрипты или сочетания плагинов могут вызывать нестабильность, визуальные баги или вылеты игры.\n\n"
            + "Рекомендуется проверять по несколько модов за раз и делать резервную копию сохранений перед крупными изменениями.");
        add("O mod '", "The mod '", "El mod '", "Мод «");
        add("' possui ", "' has ", "' tiene ", "» содержит ");
        add(" arquivo(s) já existente(s) em outro(s) mod(s) instalado(s):\n\n",
            " file(s) that already exist in other installed mod(s):\n\n",
            " archivo(s) que ya existen en otro(s) mod(s) instalado(s):\n\n",
            " файл(ов), уже присутствующих в других установленных модах:\n\n");
        add(" arquivos)\n", " files)\n", " archivos)\n", " файлов)\n");
        add("Deseja substituir os arquivos iguais com os arquivos deste mod ou cancelar a instalação?",
            "Do you want to replace the matching files with this mod's files or cancel the installation?",
            "¿Deseas reemplazar los archivos coincidentes con los de este mod o cancelar la instalación?",
            "Заменить совпадающие файлы файлами из этого мода или отменить установку?");
        add("Configure uma pasta válida do Skyrim LE em OPÇÕES -> Geral para instalar e gerenciar mods.",
            "Set a valid Skyrim LE folder in OPTIONS -> General to install and manage mods.",
            "Configura una carpeta válida de Skyrim LE en OPCIONES -> General para instalar y gestionar mods.",
            "Укажите корректную папку Skyrim LE в НАСТРОЙКИ -> Общие для установки и управления модами.");
        add("Nenhum mod instalado ainda.\nToque em INSTALAR abaixo para importar arquivos .zip, .7z ou .rar (com suporte automático a FOMOD).",
            "No mods installed yet.\nTap INSTALL below to import .zip, .7z or .rar archives (with automatic FOMOD support).",
            "Ningún mod instalado todavía.\nToca INSTALAR abajo para importar archivos .zip, .7z o .rar (con soporte automático de FOMOD).",
            "Моды пока не установлены.\nНажмите УСТАНОВИТЬ ниже, чтобы импортировать архивы .zip, .7z или .rar (с автоматической поддержкой FOMOD).");
        add("por", "by", "por", "от");
        add("Ativo", "Active", "Activo", "Активен");
        add("Inativo", "Inactive", "Inactivo", "Отключён");

        /* ==================== INI EDITOR TAB ==================== */
        add("INI", "INI", "INI", "INI");
        add("Skyrim.ini", "Skyrim.ini", "Skyrim.ini", "Skyrim.ini");
        add("SkyrimPrefs.ini", "SkyrimPrefs.ini", "SkyrimPrefs.ini", "SkyrimPrefs.ini");
        add("Configure uma pasta válida do Skyrim LE em Geral para editar, importar ou exportar os arquivos INI.",
            "Set a valid Skyrim LE folder in General to edit, import, or export INI files.",
            "Configura una carpeta válida de Skyrim LE en General para editar, importar o exportar los archivos INI.",
            "Укажите корректную папку Skyrim LE во вкладке Общие для редактирования, импорта или экспорта INI-файлов.");
        add("Somente configurações não presentes no launcher são aplicadas via INI. As opções gerenciadas pelo launcher (resolução, gráficos, sombras, FPS, VSync, idioma, uGrids e Bink) sempre prevalecem.",
            "Only settings not present in the launcher are applied via INI. Launcher-managed options (resolution, graphics, shadows, FPS, VSync, language, uGrids, and Bink) always take precedence.",
            "Solo se aplican mediante INI las configuraciones que no existen en el launcher. Las opciones gestionadas por el launcher (resolución, gráficos, sombras, FPS, VSync, idioma, uGrids y Bink) siempre prevalecen.",
            "Через INI применяются только параметры, отсутствующие в лаунчере. Настройки лаунчера (разрешение, графика, тени, FPS, VSync, язык, uGrids и Bink) всегда имеют приоритет.");
        add("Importar .ini", "Import .ini", "Importar .ini", "Импорт .ini");
        add("Exportar .ini", "Export .ini", "Exportar .ini", "Экспорт .ini");
        add("Aplicar INI", "Apply INI", "Aplicar INI", "Применить INI");
        add("Falha ao gravar arquivo INI.", "Failed to write INI file.", "Error al escribir el archivo INI.", "Не удалось записать INI-файл.");
        add("salvo! Configurações do launcher prevaleceram.",
            "saved! Launcher settings prevailed.",
            "guardado! Prevalecieron las opciones del launcher.",
            "сохранён! Настройки лаунчера сохранили приоритет.");
        add("importado! Configurações do launcher prevaleceram.",
            "imported! Launcher settings prevailed.",
            "importado! Prevalecieron las opciones del launcher.",
            "импортирован! Настройки лаунчера сохранили приоритет.");
        add("exportado com sucesso!", "exported successfully!", "exportado con éxito!", "успешно экспортирован!");
        add("Arquivo INI muito grande (máx. 2 MB).", "INI file too large (max 2 MB).", "Archivo INI demasiado grande (máx. 2 MB).", "INI-файл слишком большой (макс. 2 МБ).");
        add("Arquivo inválido: selecione um arquivo de texto .ini.",
            "Invalid file: please select a plain-text .ini file.",
            "Archivo inválido: selecciona un archivo de texto .ini.",
            "Неверный файл: выберите текстовый файл .ini.");
        add("Erro ao importar INI: ", "Error importing INI: ", "Error al importar INI: ", "Ошибка импорта INI: ");
        add("Erro ao exportar INI: ", "Error exporting INI: ", "Error al exportar INI: ", "Ошибка экспорта INI: ");

        /* ==================== BUTTON MAPPER ==================== */
        add("Aguardando botão físico para: ", "Waiting for physical button for: ", "Esperando botón físico para: ", "Ожидание кнопки геймпада для: ");
        add("Toque em uma ação Xbox abaixo e pressione o botão desejado no controle físico (PS4, Switch Pro, Xbox ou genérico).",
            "Tap an Xbox action below and press the desired button on your physical controller (PS4, Switch Pro, Xbox, or generic).",
            "Toca una acción de Xbox abajo y presiona el botón deseado en tu mando físico (PS4, Switch Pro, Xbox o genérico).",
            "Нажмите на действие Xbox ниже, затем нажмите нужную кнопку на физическом геймпаде (PS4, Switch Pro, Xbox или обычном).");
        add("Nenhum controle físico conectado.", "No physical controller connected.", "Ningún mando físico conectado.", "Физический геймпад не подключён.");
        add("Controle:", "Controller:", "Mando:", "Геймпад:");
        add("Periféricos:", "Peripherals:", "Periféricos:", "Периферия:");
        add("Teclado Físico OK", "Physical Keyboard OK", "Teclado Físico OK", "Физ. клавиатура ОК");
        add("Mouse Físico OK", "Physical Mouse OK", "Ratón Físico OK", "Физ. мышь ОК");
        add("Genérico → Emulado Xbox", "Generic → Emulated Xbox", "Genérico → Emulado Xbox", "Обычный → Эмуляция Xbox");
        add("PlayStation (PS4/PS5) → Emulado como Xbox", "PlayStation (PS4/PS5) → Emulated as Xbox", "PlayStation (PS4/PS5) → Emulado como Xbox", "PlayStation (PS4/PS5) → Эмуляция Xbox");
        add("NS → Emulado como Xbox", "NS → Emulated as Xbox", "NS → Emulado como Xbox", "NS → Эмуляция Xbox");
        add("NS → Xbox", "NS → Xbox", "NS → Xbox", "NS → Xbox");
        add("PlayStation → Xbox", "PlayStation → Xbox", "PlayStation → Xbox", "PlayStation → Xbox");
        add("Salvar", "Save", "Guardar", "Сохранить");
        add("Xbox (Nativo)", "Xbox (Native)", "Xbox (Nativo)", "Xbox (Нативный)");
        add("Controle Genérico → Emulado como Xbox", "Generic Controller → Emulated as Xbox", "Mando Genérico → Emulado como Xbox", "Обычный геймпад → Эмуляция Xbox");
        add("Sul (A / ✕)", "South (A / ✕)", "Sur (A / ✕)", "Низ (A / ✕)");
        add("Leste (B / ○)", "East (B / ○)", "Este (B / ○)", "Право (B / ○)");
        add("Oeste (X / □)", "West (X / □)", "Oeste (X / □)", "Лево (X / □)");
        add("Norte (Y / △)", "North (Y / △)", "Norte (Y / △)", "Верх (Y / △)");
        add("L3 (Stick Esq.)", "L3 (Left Stick)", "L3 (Stick Izq.)", "L3 (Левый стик)");
        add("R3 (Stick Dir.)", "R3 (Right Stick)", "R3 (Stick Der.)", "R3 (Правый стик)");
        add("Configurações salvas", "Settings saved", "Configuración guardada", "Настройки сохранены");
        add("Erro ao salvar: ", "Save error: ", "Error al guardar: ", "Ошибка сохранения: ");
        add("Falha ao Importar Driver GPU", "Failed to Import GPU Driver", "Error al Importar Driver GPU", "Ошибка импорта драйвера GPU");

        /* Physical Controller Selector & Always Use Current */
        add("Controle Físico Principal", "Primary Physical Controller", "Control Físico Principal", "Основной физический геймпад");
        add("Escolha qual controle físico usar quando houver mais de um conectado (Bluetooth/USB)",
            "Choose which physical controller to use when multiple controllers are connected (Bluetooth/USB)",
            "Elige qué control físico usar cuando hay más de uno conectado (Bluetooth/USB)",
            "Выберите основной геймпад, если подключено несколько (Bluetooth/USB)");
        add("Automático (Qualquer controle)", "Automatic (Any controller)", "Automático (Cualquier control)", "Авто (Любой геймпад)");
        add("Salvo — desconectado", "Saved — disconnected", "Guardado — desconectado", "Сохранён — отключён");
        add("Sempre usar o controle atual", "Always use current controller", "Usar siempre el control actual", "Всегда использовать текущий геймпад");
        add("Salva o controle selecionado como o principal sempre, mesmo quando houver mais de um controle conectado",
            "Saves the selected controller as the primary controller permanently, even when multiple controllers are connected",
            "Guarda el control seleccionado como principal siempre, incluso cuando haya varios controles conectados",
            "Закрепляет выбранный геймпад как основной, даже если подключено несколько контроллеров");
        add("Modo de controle: Automático", "Controller mode: Automatic", "Modo de control: Automático", "Режим геймпада: Авто");
        add("Controle principal salvo: ", "Primary controller saved: ", "Control principal guardado: ", "Основной геймпад сохранён: ");
        add("Controle selecionado: ", "Selected controller: ", "Control seleccionado: ", "Выбран геймпад: ");
        add("Lista de controles atualizada.", "Controller list refreshed.", "Lista de controles actualizada.", "Список геймпадов обновлён.");
        add("Conecte um controle físico primeiro para salvá-lo como principal.",
            "Connect a physical controller first to save it as primary.",
            "Conecta primero un control físico para guardarlo como principal.",
            "Сначала подключите физический геймпад, чтобы сохранить его как основной.");
        add("Trava de controle principal desativada.",
            "Primary controller lock disabled.",
            "Bloqueo de control principal desactivado.",
            "Закрепление основного геймпада отключено.");
        add("Ícones de Botões no Jogo", "In-Game Button Icons", "Iconos de Botones en el Juego", "Иконки кнопок в игре");
        add("Define os ícones de botões exibidos nos menus e HUD do jogo (Automático detecta PlayStation vs Xbox/Switch/Genérico)",
            "Sets button icons shown in in-game menus and HUD (Auto detects PlayStation vs Xbox/Switch/Generic)",
            "Define los iconos de botones mostrados en menús y HUD del juego (Automático detecta PlayStation vs Xbox/Switch/Genérico)",
            "Задаёт иконки кнопок в меню и интерфейсе игры (Авто определяет PlayStation или Xbox/Switch)");
        add("Automático (PS4/PS5 → PlayStation | Demais → Xbox)",
            "Automatic (PS4/PS5 → PlayStation | Others → Xbox)",
            "Automático (PS4/PS5 → PlayStation | Demás → Xbox)",
            "Авто (PS4/PS5 → PlayStation | Остальные → Xbox)");
        add("Xbox (A / B / X / Y)", "Xbox (A / B / X / Y)", "Xbox (A / B / X / Y)", "Xbox (A / B / X / Y)");
        add("PlayStation (✕ / ○ / □ / △)", "PlayStation (✕ / ○ / □ / △)", "PlayStation (✕ / ○ / □ / △)", "PlayStation (✕ / ○ / □ / △)");

        /* ==================== IN-GAME QUICK SETTINGS DRAWER & LOADING ==================== */
        add("Menu Rápido", "Quick Menu", "Menú Rápido", "Быстрое меню");
        add("Save", "Save", "Guardar", "Сохранить");
        add("Controle", "Controls", "Controles", "Управление");
        add("Ações Rápidas de Save", "Quick Save Actions", "Acciones Rápidas de Guardado", "Быстрое сохранение");
        add("Save Rápido", "Quick Save", "Guardado Rápido", "Быстрое сохр.");
        add("Load Rápido", "Quick Load", "Carga Rápida", "Быстрая загр.");
        add("Save rápido solicitado!", "Quick Save requested!", "¡Guardado rápido solicitado!", "Быстрое сохранение запрошено!");
        add("Load rápido solicitado!", "Quick Load requested!", "¡Carga rápida solicitada!", "Быстрая загрузка запрошена!");
        add("Usa o sistema nativo de QuickSave / QuickLoad do Skyrim. Funciona durante o gameplay fora de telas de carregamento.",
            "Uses Skyrim's native QuickSave / QuickLoad system. Works during live gameplay outside loading screens.",
            "Usa el sistema nativo de QuickSave / QuickLoad de Skyrim. Funciona durante el juego fuera de pantallas de carga.",
            "Использует встроенную систему QuickSave / QuickLoad в Skyrim. Работает во время игры вне экранов загрузки.");
        add("FXAA (Tempo Real)", "FXAA (Real-Time)", "FXAA (Tiempo Real)", "FXAA (Реальное время)");
        add("Suavização nativa do Skyrim (único passo, sincronizado com Opções)",
            "Skyrim native smoothing (single pass, synced with Options)",
            "Suavizado nativo de Skyrim (un solo paso, sincronizado con Opciones)",
            "Нативное сглаживание Skyrim (один проход, синхронизируется с Настройками)");
        add("Arraste o dedo na tela para mover a mira (sem seta, lado a lado com botões)",
            "Drag finger on screen to aim (no cursor arrow, side-by-side with buttons)",
            "Arrastra el dedo en pantalla para apuntar (sin flecha, junto a los botones)",
            "Водите пальцем по экрану для обзора (без курсора, рядом с кнопками)");
        add("Gamepad Virtual", "Virtual Gamepad", "Mando Virtual", "Виртуальный геймпад");
        add("Gamepad Virtual Ativo", "Virtual Gamepad Active", "Mando Virtual Activo", "Виртуальный геймпад активен");
        add("Inicializando motor gráfico...", "Initializing graphics engine...", "Inicializando motor gráfico...", "Инициализация графического движка...");
        add("Carregando dados do jogo e mods...", "Loading game data and mods...", "Cargando datos del juego y mods...", "Загрузка данных игры и модов...");
        add("Carregando save selecionado...", "Loading selected save...", "Cargando partida seleccionada...", "Загрузка выбранного сохранения...");
        add("Abrindo tela de carregamento do Skyrim...", "Opening Skyrim loading screen...", "Abriendo pantalla de carga de Skyrim...", "Открытие экрана загрузки Skyrim...");

        /* ==================== COMPLETE AUDIT ADDITIONS ==================== */
        add("256 px (Ultra Leve)", "256 px (Ultra Light)", "256 px (Ultra Ligero)", "256 px (Ультралёгкий)");
        add("1024 px (Recomendado)", "1024 px (Recommended)", "1024 px (Recomendado)", "1024 px (Рекомендуется)");
        add("Natural (Aprimorado)", "Natural (Enhanced)", "Natural (Mejorado)", "Естественный (Улучшенный)");
        add("Frio (Remove tom amarelado)", "Cool (Removes yellow tint)", "Frío (Elimina tono amarillento)", "Холодный (Убирает желтизну)");
        add("MTE GPU (Sempre Ativo)", "MTE GPU (Always On)", "MTE GPU (Siempre Activo)", "MTE GPU (Всегда вкл.)");
        add("Desativado (Apenas BCn Nativo)", "Disabled (Native BCn Only)", "Desactivado (Solo BCn Nativo)", "Выключено (Только нативный BCn)");
        add("Custom (Legado)", "Custom (Legacy)", "Personalizado (Legado)", "Пользовательский (Устаревший)");
        add("Acesso aos Arquivos", "File Access", "Acceso a Archivos", "Доступ к файлам");
        add("Conceder", "Grant", "Conceder", "Разрешить");
        add("Depois", "Later", "Más tarde", "Позже");
        add("Analógicos", "Analog Sticks", "Analógicos", "Стики");
        add("Botões:", "Buttons:", "Botones:", "Кнопки:");
        add("Nv.", "Lv.", "Nv.", "Ур.");
        add("Driver removido: ", "Driver removed: ", "Controlador eliminado: ", "Драйвер удалён: ");
        add("Controla a mira arrastando na tela (independente do analógico direito)",
            "Controls camera aim by dragging on screen (independent of right stick)",
            "Controla la cámara arrastrando en pantalla (independiente del stick derecho)",
            "Управление камерой касанием экрана (независимо от правого стика)");
        add("Velocidade da mira por toque na tela (padrão 40% = 0.35x)",
            "Touch-screen aim speed (default 40% = 0.35x)",
            "Velocidad de mira táctil en pantalla (predeterminado 40% = 0.35x)",
            "Скорость сенсорного обзора (по умолчанию 40% = 0.35x)");
        add("Suaviza micro-movimentos da mira na tela mantendo giros rápidos instantâneos (sem efeito nos analógicos)",
            "Smooths micro-movements on touch aim while keeping fast turns instant (no effect on analog sticks)",
            "Suaviza micromovimientos de la mira táctil manteniendo giros rápidos instantáneos (sin efecto en analógicos)",
            "Сглаживает микродвижения сенсорной камеры, сохраняя быстрые повороты (не влияет на стики)");
        add("Posição, escala, opacidade, 7 cores monocromáticas, formato, ícones Skyrim, rotação e sensibilidade",
            "Position, scale, opacity, monochrome colors, shape, Skyrim icons, rotation and sensitivity",
            "Posición, escala, opacidad, colores monocromáticos, formato, iconos Skyrim, rotación y sensibilidad",
            "Позиция, масштаб, прозрачность, цвета, форма, иконки Skyrim, поворот и чувствительность");
        add("Personalize o mapeamento de controles Xbox, PS4, Switch Pro e genéricos",
            "Customize button mapping for Xbox, PS4, Switch Pro and generic controllers",
            "Personaliza el mapeo de mandos Xbox, PS4, Switch Pro y genéricos",
            "Настройте раскладку для контроллеров Xbox, PS4, Switch Pro и других");
        add("Escolha os ícones exibidos nos menus e HUD (Xbox Estilizado é opcional, no mesmo padrão visual dos ícones PlayStation)",
            "Choose icons shown in menus and HUD (Stylized Xbox is optional, matching PlayStation icon style)",
            "Elige los iconos mostrados en menús y HUD (Xbox Estilizado es opcional, mismo estilo visual que PlayStation)",
            "Выберите иконки в меню и HUD (Стилизованный Xbox опционален, в стиле иконок PlayStation)");
        add("Ordem de plugins (plugins.txt + loadorder.txt) salva!",
            "Plugin load order (plugins.txt + loadorder.txt) saved!",
            "¡Orden de plugins (plugins.txt + loadorder.txt) guardado!",
            "Порядок плагинов (plugins.txt + loadorder.txt) сохранён!");
        add("Mods aplicados e plugins.txt atualizado!",
            "Mods applied and plugins.txt updated!",
            "¡Mods aplicados y plugins.txt actualizado!",
            "Моды применены и plugins.txt обновлён!");
        add("Erro: ", "Error: ", "Error: ", "Ошибка: ");

        /* GpuDriverManager messages */
        add("Nenhum arquivo .zip selecionado.", "No .zip file selected.", "Ningún archivo .zip seleccionado.", "Файл .zip не выбран.");
        add("Falha ao criar diretório temporário de extração.", "Failed to create temporary extraction directory.", "Error al crear directorio temporal de extracción.", "Не удалось создать временную папку распаковки.");
        add("Não foi possível abrir o arquivo .zip.", "Could not open .zip file.", "No se pudo abrir el archivo .zip.", "Не удалось открыть файл .zip.");
        add("Pacote inválido: meta.json não encontrado no .zip do driver.", "Invalid package: meta.json not found in driver .zip.", "Paquete inválido: meta.json no encontrado en el .zip del controlador.", "Некорректный пакет: meta.json не найден в .zip драйвера.");
        add("Pacote inválido: meta.json malformado (", "Invalid package: malformed meta.json (", "Paquete inválido: meta.json malformado (", "Некорректный пакет: повреждён meta.json (");
        add("Pacote inválido: meta.json precisa conter 'name' e 'libraryName'.", "Invalid package: meta.json must contain 'name' and 'libraryName'.", "Paquete inválido: meta.json debe contener 'name' y 'libraryName'.", "Некорректный пакет: meta.json должен содержать 'name' и 'libraryName'.");
        add("Pacote inválido: libraryName contém caminho não permitido.", "Invalid package: libraryName contains disallowed path.", "Paquete inválido: libraryName contiene una ruta no permitida.", "Некорректный пакет: libraryName содержит недопустимый путь.");
        add("Pacote inválido: biblioteca não encontrada no .zip: ", "Invalid package: library not found in .zip: ", "Paquete inválido: biblioteca no encontrada en el .zip: ", "Некорректный пакет: библиотека не найдена в .zip: ");
        add("Pacote inválido: não é um binário ELF ARM64 (aarch64) válido: ", "Invalid package: not a valid ARM64 (aarch64) ELF binary: ", "Paquete inválido: no es un binario ELF ARM64 (aarch64) válido: ", "Некорректный пакет: некорректный ARM64 (aarch64) ELF-файл: ");
        add("Falha ao instalar driver em ", "Failed to install driver in ", "Error al instalar controlador en ", "Не удалось установить драйвер в ");
        add("Driver importado: ", "Driver imported: ", "Controlador importado: ", "Драйвер импортирован: ");
        add("Erro ao importar driver .zip: ", "Error importing driver .zip: ", "Error al importar controlador .zip: ", "Ошибка импорта драйвера .zip: ");

        /* Mod Manager, FOMOD, SKSE Installer & Live FPS additions */
        add("Cancelar", "Cancel", "Cancelar", "Отмена");
        add("Atualizar", "Refresh", "Actualizar", "Обновить");
        add("Extraindo", "Extracting", "Extrayendo", "Распаковка");
        add("Extraindo e verificando arquivos...", "Extracting and verifying files...", "Extrayendo y verificando archivos...", "Распаковка и проверка файлов...");
        add("Analisando pacote oficial do SKSE 1.7.3...", "Analyzing official SKSE 1.7.3 package...", "Analizando paquete oficial de SKSE 1.7.3...", "Анализ официального пакета SKSE 1.7.3...");
        add("Instalação cancelada.", "Installation cancelled.", "Instalación cancelada.", "Установка отменена.");
        add("Ordem de mods atualizada.", "Mod load order updated.", "Orden de mods actualizado.", "Порядок модов обновлён.");
        add("ativado.", "enabled.", "activado.", "включён.");
        add("desativado.", "disabled.", "desactivado.", "отключён.");
        add("Instalar Mod (FOMOD)", "Install Mod (FOMOD)", "Instalar Mod (FOMOD)", "Установить мод (FOMOD)");
        add("Pronto para instalar", "Ready to install", "Listo para instalar", "Готово к установке");
        add("Este pacote FOMOD não possui opções extras para escolher. Deseja instalar?",
            "This FOMOD package has no extra options to choose. Do you want to install?",
            "Este paquete FOMOD no tiene opciones adicionales para elegir. ¿Deseas instalar?",
            "В этом пакете FOMOD нет дополнительных параметров. Установить?");
        add("Aplica na hora com física Havok sincronizada e salva no Launcher.",
            "Applies immediately with synced Havok physics and saves to Launcher.",
            "Se aplica al instante con física Havok sincronizada y se guarda en el Launcher.",
            "Применяется сразу с синхронизацией физики Havok и сохраняется в лаунчере.");
        add("Modo da Câmera na Tela",
            "Touch-Screen Camera Mode",
            "Modo de Cámara en Pantalla",
            "Режим сенсорной камеры");
        add("Mouse", "Mouse", "Ratón", "Мышь");
        add("Touch Nativo", "Native Touch", "Táctil Nativo", "Нативный тач");
        add("Touch Nativo gira a câmera direto em ângulo real para o dedo, sem emular mouse ou analógico",
            "Native Touch rotates the camera directly in real angles for fingers, without emulating a mouse or analog stick",
            "Táctil Nativo gira la cámara directamente en ángulo real para el dedo, sin emular ratón ni analógico",
            "Нативный тач вращает камеру напрямую в реальных углах без эмуляции мыши или стика");
        add("Baixa Latência (Toque e Controle)",
            "Low Latency (Touch & Controller)",
            "Baja Latencia (Táctil y Mando)",
            "Низкая задержка (Тач и геймпад)");
        add("Processa toques e controles físicos sem buffer de VSync para resposta mais rápida",
            "Processes touch and physical controllers without VSync buffering for faster response",
            "Procesa toques y mandos físicos sin búfer de VSync para una respuesta más rápida",
            "Обрабатывает касания и геймпады без буфера VSync для более быстрого отклика");

        /* ==================== v0.7b r3: MOD LIST EXPORT/IMPORT & COMPLETE 4-LANG AUDIT ==================== */
        add("Cancelando...", "Cancelling...", "Cancelando...", "Отмена...");
        add("Concluído", "Done", "Completado", "Готово");
        add("Automático", "Automatic", "Automático", "Автоматически");
        add("Nv. ", "Lv. ", "Nv. ", "Ур. ");
        add("Mods: ", "Mods: ", "Mods: ", "Моды: ");
        add("  |  Plugins: ", "  |  Plugins: ", "  |  Plugins: ", "  |  Плагины: ");
        add("  [MASTER]", "  [MASTER]", "  [MASTER]", "  [МАСТЕР]");
        add("Mod: ", "Mod: ", "Mod: ", "Мод: ");
        add("Mod instalado: ", "Mod installed: ", "Mod instalado: ", "Мод установлен: ");
        add(" arquivos)", " files)", " archivos)", " файлов)");
        add("INSTALADOR FOMOD — ", "FOMOD INSTALLER — ", "INSTALADOR FOMOD — ", "УСТАНОВЩИК FOMOD — ");
        add("Etapa ", "Step ", "Paso ", "Шаг ");
        add("Botão", "Button", "Botón", "Кнопка");
        add("Gameplay", "Gameplay", "Juego", "Геймплей");
        add("Craft", "Crafting", "Fabricación", "Крафт");
        add("Lockpick", "Lockpicking", "Ganzúa", "Взлом");

        /* Mod List Export / Import UI & Packager */
        add("Lista de Mods", "Mod List", "Lista de Mods", "Список модов");
        add("LISTA DE MODS", "MOD LIST", "LISTA DE MODS", "СПИСОК МОДОВ");
        add("Configure primeiro uma pasta válida do Skyrim LE.",
            "Please configure a valid Skyrim LE folder first.",
            "Configura primero una carpeta válida de Skyrim LE.",
            "Сначала укажите корректную папку Skyrim LE.");
        add("Exportar Lista de Mods", "Export Mod List", "Exportar Lista de Mods", "Экспорт списка модов");
        add("Exportar", "Export", "Exportar", "Экспорт");
        add("Nenhum mod ativo para exportar.",
            "No active mods to export.",
            "No hay mods activos para exportar.",
            "Нет активных модов для экспорта.");
        add("Compacta apenas os mods atualmente ativos e a ordem atual dos plugins em um único arquivo .zip (sem arquivos originais do jogo) para backup ou compartilhamento.",
            "Packs only currently active mods and the current plugin load order into a single .zip file (without original game files) for backup or sharing.",
            "Empaqueta solo los mods actualmente activos y el orden actual de plugins en un único archivo .zip (sin archivos originales del juego) para respaldo o compartir.",
            "Упаковывает только активные моды и текущий порядок плагинов в один файл .zip (без оригинальных файлов игры) для резервной копии или обмена.");
        add("Importar Lista de Mods", "Import Mod List", "Importar Lista de Mods", "Импорт списка модов");
        add("Importar", "Import", "Importar", "Импорт");
        add("Carrega um arquivo .zip de Lista de Mods e mescla com seus mods atuais sem quebrar a ordem dos plugins, perguntando antes de substituir arquivos em conflito.",
            "Loads a Mod List .zip file and merges it with your current mods without breaking plugin order, asking before replacing conflicting files.",
            "Carga un archivo .zip de Lista de Mods y lo combina con tus mods actuales sin romper el orden de plugins, preguntando antes de reemplazar archivos en conflicto.",
            "Загружает .zip-архив списка модов и объединяет его с текущими модами без нарушения порядка плагинов, запрашивая подтверждение при конфликтах файлов.");
        add("Preparando arquivos dos mods ativos...",
            "Preparing active mod files...",
            "Preparando archivos de los mods activos...",
            "Подготовка файлов активных модов...");
        add("Não foi possível gravar o arquivo selecionado.",
            "Could not write to the selected file.",
            "No se pudo escribir en el archivo seleccionado.",
            "Не удалось записать выбранный файл.");
        add("Lista de Mods Exportada", "Mod List Exported", "Lista de Mods Exportada", "Список модов экспортирован");
        add("Exportação concluída com sucesso!",
            "Export completed successfully!",
            "¡Exportación completada con éxito!",
            "Экспорт успешно завершён!");
        add("Mods ativos exportados: ", "Active mods exported: ", "Mods activos exportados: ", "Экспортировано активных модов: ");
        add("Arquivos empacotados: ", "Files packed: ", "Archivos empaquetados: ", "Упаковано файлов: ");
        add("Plugins na ordem salva: ", "Plugins in saved order: ", "Plugins en el orden guardado: ", "Плагинов в сохранённом порядке: ");
        add("Tamanho dos dados: ", "Data size: ", "Tamaño de los datos: ", "Размер данных: ");
        add("Exportação cancelada.", "Export cancelled.", "Exportación cancelada.", "Экспорт отменён.");
        add("Falha ao Exportar Lista de Mods", "Failed to Export Mod List", "Error al Exportar Lista de Mods", "Ошибка экспорта списка модов");
        add("Analisando pacote e verificando conflitos...",
            "Analyzing package and checking conflicts...",
            "Analizando paquete y verificando conflictos...",
            "Анализ пакета и проверка конфликтов...");
        add("Não foi possível abrir o arquivo selecionado.",
            "Could not open the selected file.",
            "No se pudo abrir el archivo seleccionado.",
            "Не удалось открыть выбранный файл.");
        add("Falha ao Ler Lista de Mods", "Failed to Read Mod List", "Error al Leer Lista de Mods", "Ошибка чтения списка модов");
        add("Mods no pacote: ", "Mods in package: ", "Mods en el paquete: ", "Модов в пакете: ");
        add("Tamanho estimado: ", "Estimated size: ", "Tamaño estimado: ", "Ожидаемый размер: ");
        add("Conflitos detectados com seus mods atuais:",
            "Conflicts detected with your current mods:",
            "Conflictos detectados con tus mods actuales:",
            "Обнаружены конфликты с текущими модами:");
        add("Mods já instalados: ", "Already installed mods: ", "Mods ya instalados: ", "Уже установленные моды: ");
        add("Arquivos em comum com outros mods: ",
            "Files shared with other mods: ",
            "Archivos en común con otros mods: ",
            "Общие файлы с другими модами: ");
        add("Deseja substituir os arquivos existentes pelos da lista importada ou manter os seus arquivos atuais?",
            "Do you want to replace existing files with those from the imported list, or keep your current files?",
            "¿Deseas reemplazar los archivos existentes por los de la lista importada o mantener tus archivos actuales?",
            "Заменить существующие файлы файлами из импортируемого списка или сохранить ваши текущие файлы?");
        add("Substituir existentes", "Replace existing", "Reemplazar existentes", "Заменить существующие");
        add("Manter meus arquivos", "Keep my files", "Mantener mis archivos", "Оставить мои файлы");
        add("Nenhum conflito detectado. Os mods e a ordem de plugins serão mesclados com sua lista atual.",
            "No conflicts detected. Mods and plugin load order will be merged with your current list.",
            "No se detectaron conflictos. Los mods y el orden de plugins se combinarán con tu lista actual.",
            "Конфликтов не обнаружено. Моды и порядок плагинов будут объединены с вашим текущим списком.");
        add("Extraindo e mesclando mods...",
            "Extracting and merging mods...",
            "Extrayendo y combinando mods...",
            "Распаковка и объединение модов...");
        add("Lista de Mods Importada", "Mod List Imported", "Lista de Mods Importada", "Список модов импортирован");
        add("Importação e mesclagem concluídas!",
            "Import and merge completed!",
            "¡Importación y combinación completadas!",
            "Импорт и объединение завершены!");
        add("Novos mods instalados: ", "New mods installed: ", "Nuevos mods instalados: ", "Установлено новых модов: ");
        add("Mods atualizados/substituídos: ", "Mods updated/replaced: ", "Mods actualizados/reemplazados: ", "Обновлено/заменено модов: ");
        add("Mods mantidos sem alterar: ", "Mods kept unchanged: ", "Mods mantenidos sin cambios: ", "Модов оставлено без изменений: ");
        add("Total de plugins organizados: ", "Total organized plugins: ", "Total de plugins organizados: ", "Всего упорядочено плагинов: ");
        add("Importação cancelada. Seus mods atuais foram preservados.",
            "Import cancelled. Your current mods were preserved.",
            "Importación cancelada. Se conservaron tus mods actuales.",
            "Импорт отменён. Ваши текущие моды сохранены.");
        add("Falha ao Importar Lista de Mods", "Failed to Import Mod List", "Error al Importar Lista de Mods", "Ошибка импорта списка модов");
        add("Destino inválido.", "Invalid destination.", "Destino inválido.", "Недопустимое назначение.");
        add("Arquivo inválido.", "Invalid file.", "Archivo inválido.", "Недопустимый файл.");
        add("Arquivo selecionado não é uma Lista de Mods válida do SKYRECOM LE.",
            "Selected file is not a valid SKYRECOM LE Mod List.",
            "El archivo seleccionado no es una Lista de Mods válida de SKYRECOM LE.",
            "Выбранный файл не является корректным списком модов SKYRECOM LE.");
        add("Formato de Lista de Mods inválido ou incompatível.",
            "Invalid or incompatible Mod List format.",
            "Formato de Lista de Mods inválido o incompatible.",
            "Некорректный или несовместимый формат списка модов.");
        add("Esta Lista de Mods não contém nenhum mod.",
            "This Mod List contains no mods.",
            "Esta Lista de Mods no contiene ningún mod.",
            "Этот список модов не содержит ни одного мода.");
        add("Parâmetros inválidos.", "Invalid parameters.", "Parámetros inválidos.", "Недопустимые параметры.");
        add("Espaço livre insuficiente no armazenamento interno (",
            "Insufficient free space in internal storage (",
            "Espacio libre insuficiente en el almacenamiento interno (",
            "Недостаточно свободного места во внутренней памяти (");
        add(" livres, necessário ~", " free, required ~", " libres, necesario ~", " свободно, требуется ~");
        add("Manifesto muito grande.", "Manifest is too large.", "Manifiesto demasiado grande.", "Манифест слишком большой.");

        /* On-Screen / Telemetry Metrics Tab (previously missing keys) */
        add("Taxa de quadros em tempo real",
            "Real-time frames per second",
            "Fotogramas por segundo en tiempo real",
            "Частота кадров в реальном времени");
        add("GPU (%)", "GPU (%)", "GPU (%)", "GPU (%)");
        add("Uso real da GPU e tempo em ms via MALVYR 9",
            "Real GPU utilization and frame time in ms via MALVYR 9",
            "Uso real de GPU y tiempo en ms vía MALVYR 9",
            "Реальная загрузка GPU и время кадра в мс через MALVYR 9");
        add("Uso total de processador",
            "Total CPU usage",
            "Uso total de procesador",
            "Общая загрузка процессора");
        add("Uso de memória do jogo e do sistema",
            "Game and system memory usage",
            "Uso de memoria del juego y del sistema",
            "Использование памяти игрой и системой");
        add("Bateria", "Battery", "Batería", "Батарея");
        add("Temperatura da bateria (°C)",
            "Battery temperature (°C)",
            "Temperatura de la batería (°C)",
            "Температура батареи (°C)");
        add("Compacto (FPS | FT | GPU%)",
            "Compact (FPS | FT | GPU%)",
            "Compacto (FPS | FT | GPU%)",
            "Компактный (FPS | FT | GPU%)");
        add("Completo (+ Pipes | UBO | MTE)",
            "Full (+ Pipes | UBO | MTE)",
            "Completo (+ Pipes | UBO | MTE)",
            "Полный (+ Pipes | UBO | MTE)");

        /* Button Icon Selector & GPU Driver */
        add("Automático (PS → PlayStation | NS → NS | Demais → Original)",
            "Automatic (PS → PlayStation | NS → NS | Others → Original)",
            "Automático (PS → PlayStation | NS → NS | Otros → Original)",
            "Автоматически (PS → PlayStation | NS → NS | Остальные → Оригинал)");
        add("Xbox (Original do Jogo)",
            "Xbox (Original Game)",
            "Xbox (Original del Juego)",
            "Xbox (Оригинальные)");
        add("NS (B / A / Y / X)",
            "NS (B / A / Y / X)",
            "NS (B / A / Y / X)",
            "NS (B / A / Y / X)");
        add("Xbox (Estilizado SKYRECOM — A / B / X / Y)",
            "Xbox (SKYRECOM Stylized — A / B / X / Y)",
            "Xbox (Estilizado SKYRECOM — A / B / X / Y)",
            "Xbox (Стилизованный SKYRECOM — A / B / X / Y)");
        add("Driver Vulkan nativo do dispositivo",
            "Native device Vulkan driver",
            "Controlador Vulkan nativo del dispositivo",
            "Системный Vulkan-драйвер устройства");

        /* SKSE 1.7.3 Installer result & diagnostic messages */
        add(" script(s) .pex verificados", " .pex script(s) verified", " script(s) .pex verificados", " скрипт(ов) .pex проверено");
        add(" arquivo(s) .psc", " .psc file(s)", " archivo(s) .psc", " файл(ов) .psc");
        add("✓ Arquivos auxiliares verificados: ", "✓ Auxiliary files verified: ", "✓ Archivos auxiliares verificados: ", "✓ Проверено вспомогательных файлов: ");
        add("Total autenticado: ", "Total verified: ", "Total verificado: ", "Всего проверено: ");
        add(" arquivo(s).", " file(s).", " archivo(s).", " файл(ов).");
        add("Arquivos com falha:", "Failed files:", "Archivos con error:", "Файлы с ошибками:");
        add("Esta DLL é 64-bit (Skyrim Special/Anniversary Edition). Use o SKSE 1.7.3 oficial (32-bit) para Skyrim Legendary Edition.",
            "This DLL is 64-bit (Skyrim Special/Anniversary Edition). Use the official 32-bit SKSE 1.7.3 for Skyrim Legendary Edition.",
            "Esta DLL es de 64 bits (Skyrim Special/Anniversary Edition). Usa SKSE 1.7.3 oficial (32 bits) para Skyrim Legendary Edition.",
            "Эта DLL 64-битная (Skyrim Special/Anniversary Edition). Используйте официальный 32-битный SKSE 1.7.3 для Skyrim Legendary Edition.");
        add("Arquivo inválido ou corrompido: não é uma DLL PE32 (32-bit) válida.",
            "Invalid or corrupted file: not a valid 32-bit PE32 DLL.",
            "Archivo inválido o corrupto: no es una DLL PE32 (32 bits) válida.",
            "Некорректный или повреждённый файл: не является 32-битной PE32 DLL.");
        add("Data/Scripts/SKSE.pex ainda não está instalado. Para SkyUI/RaceMenu/MCM, instale o pacote completo oficial skse_1_07_03.7z.",
            "Data/Scripts/SKSE.pex is not installed yet. For SkyUI/RaceMenu/MCM, install the full official skse_1_07_03.7z archive.",
            "Data/Scripts/SKSE.pex aún no está instalado. Para SkyUI/RaceMenu/MCM, instala el paquete oficial completo skse_1_07_03.7z.",
            "Data/Scripts/SKSE.pex ещё не установлен. Для SkyUI/RaceMenu/MCM установите полный официальный архив skse_1_07_03.7z.");
        add("Falha na verificação de integridade (SHA-256) após gravar skse_1_9_32.dll.",
            "Integrity check (SHA-256) failed after writing skse_1_9_32.dll.",
            "Error en la verificación de integridad (SHA-256) tras escribir skse_1_9_32.dll.",
            "Ошибка проверки целостности (SHA-256) после записи skse_1_9_32.dll.");
        add("Arquivo compactado não encontrado.", "Archive file not found.", "Archivo comprimido no encontrado.", "Архив не найден.");
        add("Pasta do Skyrim LE inválida.", "Invalid Skyrim LE folder.", "Carpeta de Skyrim LE inválida.", "Некорректная папка Skyrim LE.");
        add("Não foi possível ler o arquivo compactado (formato inválido ou corrompido).",
            "Could not read the archive (invalid or corrupted format).",
            "No se pudo leer el archivo comprimido (formato inválido o corrupto).",
            "Не удалось прочитать архив (неверный формат или файл повреждён).");
        add("Arquivo 'skse_1_9_32.dll' não foi encontrado em nenhuma pasta deste pacote. Selecione o pacote oficial do SKSE 1.7.3 (.7z/.zip).",
            "File 'skse_1_9_32.dll' was not found anywhere in this archive. Select the official SKSE 1.7.3 package (.7z/.zip).",
            "No se encontró 'skse_1_9_32.dll' en ninguna carpeta de este paquete. Selecciona el paquete oficial de SKSE 1.7.3 (.7z/.zip).",
            "Файл 'skse_1_9_32.dll' не найден в этом архиве. Выберите официальный пакет SKSE 1.7.3 (.7z/.zip).");
        add("skse_1_9_32.dll neste pacote é 64-bit (incompatível). Use o SKSE 1.7.3 oficial 32-bit.",
            "skse_1_9_32.dll in this package is 64-bit (incompatible). Use the official 32-bit SKSE 1.7.3.",
            "skse_1_9_32.dll en este paquete es de 64 bits (incompatible). Usa SKSE 1.7.3 oficial de 32 bits.",
            "skse_1_9_32.dll в этом пакете 64-битная (несовместима). Используйте официальный 32-битный SKSE 1.7.3.");
        add("skse_1_9_32.dll falhou na validação PE32 (arquivo corrompido ou inválido).",
            "skse_1_9_32.dll failed PE32 validation (corrupted or invalid file).",
            "skse_1_9_32.dll falló la validación PE32 (archivo corrupto o inválido).",
            "skse_1_9_32.dll не прошла проверку PE32 (файл повреждён или некорректен).");
        add("Data/Scripts/SKSE.pex não encontrado no pacote. Alguns mods (SkyUI/RaceMenu/MCM) exigem os scripts .pex oficiais do SKSE 1.7.3.",
            "Data/Scripts/SKSE.pex not found in archive. Some mods (SkyUI/RaceMenu/MCM) require official SKSE 1.7.3 .pex scripts.",
            "Data/Scripts/SKSE.pex no encontrado en el paquete. Algunos mods (SkyUI/RaceMenu/MCM) requieren los scripts .pex oficiales de SKSE 1.7.3.",
            "Data/Scripts/SKSE.pex не найден в архиве. Некоторым модам (SkyUI/RaceMenu/MCM) требуются официальные .pex скрипты SKSE 1.7.3.");

        /* Launcher Gamepad Navigation & Reset-Defaults Confirmation */
        add("Redefinir para Padrão", "Reset to Defaults", "Restablecer a Predeterminado", "Сбросить по умолчанию");
        add("Deseja redefinir todas as opções para os valores padrão recomendados?",
            "Do you want to reset all options to the recommended default values?",
            "¿Deseas restablecer todas las opciones a los valores predeterminados recomendados?",
            "Сбросить все настройки на рекомендуемые значения по умолчанию?");
        add("Redefinir", "Reset", "Restablecer", "Сбросить");
        add("Navegar", "Navigate", "Navegar", "Навигация");
        add("Abas", "Tabs", "Pestañas", "Вкладки");
        add("Sub-abas", "Sub-tabs", "Subpestañas", "Подвкладки");
        add("Abrir Menu Lateral com Botão Home",
            "Open Side Menu with Home Button",
            "Abrir Menú Lateral con Botón Home",
            "Открывать боковое меню кнопкой Home");
        add("Permite abrir ou fechar o menu lateral durante o jogo usando o botão Home / PS do controle físico",
            "Allows opening or closing the in-game side menu using the physical controller Home / PS button",
            "Permite abrir o cerrar el menú lateral durante el juego usando el botón Home / PS del mando físico",
            "Позволяет открывать и закрывать боковое меню в игре кнопкой Home / PS физического геймпада");

        /* Updated Credits Modal Blocks (synced with MALVYR 9 / Zydis / PE32-JIT / ModSanity) */
        add("Aviso: os componentes abaixo são projetos independentes de seus respectivos autores, utilizados exclusivamente sob suas licenças open-source. Seus autores não participaram, não patrocinam e não endossam o SKYRECOM LE.\n\n"
            + "• PCRecomp (sp00nz) — Base de ferramentas para recompilação estática (Licença MIT; inclui blast / zlib por Mark Adler).\n"
            + "• MALVYR 9 & MALVYR Texture Engine (MTE) — Motor gráfico nativo Vulkan para Android/Mali TBDR, compilação paralela M9Async e transcodificação direta BCn → ASTC 4x4.\n"
            + "• SDL3 (Simple DirectMedia Layer 3 — Sam Lantinga e contribuidores) — Gerenciamento de janela, entrada e áudio no Android (Licença zlib).\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & MonoGame Team / FNA-XNA) — Reimplementação de XAudio2 / X3DAudio (Licença zlib).\n"
            + "• FFmpeg — Decodificação de áudio WMAv1/WMAv2/WMAPro via biblioteca dinâmica (Licença LGPLv2.1+, sem código GPL).\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws) — Suporte a drivers Vulkan customizados em GPUs Adreno (Licença BSD-2-Clause).\n"
            + "• libarchive (Tim Kientzle e contribuidores — Licença BSD-2-Clause), XZ Utils / liblzma (Tukaani Project — Licença 0BSD) & zlib (Licença zlib) — Extração clean-room de mods (.zip, .7z, .rar).\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz e contribuidores — Licença GNU GPLv3) — Motor nativo ARM64 de compilação de animações e behaviors Nemesis / FNIS / Pandora para Skyrim LE.\n"
            + "• serde-hkx (SARDONYX — Licenças MIT / Apache-2.0) — Serialização e conversão nativa de arquivos Havok HKX 32-bit LE.\n"
            + "• Microsoft STL (Microsoft Corporation e contribuidores — Licença Apache-2.0 com LLVM Exception) — Runtime C++ padrão open-source (msvcp140) carregado sob demanda para plugins SKSE compilados com MSVC.\n"
            + "• Android NDK (libc++_shared) — Biblioteca padrão C++ no Android (Licença Apache-2.0 com LLVM Exception).\n"
            + "• Vulkan-Headers & SPIRV-Headers (Khronos Group — Licenças Apache-2.0 / MIT).\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — Licença MIT) — Decodificador x86-32 utilizado pelo SKYRECOM-PE32-JIT.\n"
            + "• Carregador Clean-Room PE32 & SKYRECOM-PE32-JIT ARM64 (SKYRECOM LE — Licença GPLv3, zero arquivos SKSE/Skyrim embutidos): executa a DLL oficial skse_1_9_32.dll e plugins .dll fornecidos pelo próprio usuário em sua pasta do jogo.",
            "Notice: the components below are independent projects by their respective authors, used solely under their open-source licenses. Their authors did not participate in, sponsor, or endorse SKYRECOM LE.\n\n"
            + "• PCRecomp (sp00nz) — Static recompilation tooling foundation (MIT License; includes blast / zlib by Mark Adler).\n"
            + "• MALVYR 9 & MALVYR Texture Engine (MTE) — Native Vulkan graphics engine for Android/Mali TBDR, parallel M9Async compilation, and direct BCn → ASTC 4x4 transcoding.\n"
            + "• SDL3 (Simple DirectMedia Layer 3 — Sam Lantinga and contributors) — Android window, input, and audio management (zlib License).\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & MonoGame Team / FNA-XNA) — XAudio2 / X3DAudio reimplementation (zlib License).\n"
            + "• FFmpeg — WMAv1/WMAv2/WMAPro audio decoding via dynamic library (LGPLv2.1+ License, no GPL code).\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws) — Custom Vulkan driver support on Adreno GPUs (BSD-2-Clause License).\n"
            + "• libarchive (Tim Kientzle and contributors — BSD-2-Clause License), XZ Utils / liblzma (Tukaani Project — 0BSD License) & zlib (zlib License) — Clean-room mod extraction (.zip, .7z, .rar).\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz and contributors — GNU GPLv3 License) — Native ARM64 Nemesis / FNIS / Pandora behavior & animation compiler for Skyrim LE.\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0 Licenses) — Native 32-bit LE Havok HKX serialization and conversion.\n"
            + "• Microsoft STL (Microsoft Corporation and contributors — Apache-2.0 License with LLVM Exception) — Open-source C++ standard runtime (msvcp140) loaded on demand for MSVC-compiled SKSE plugins.\n"
            + "• Android NDK (libc++_shared) — C++ standard library on Android (Apache-2.0 License with LLVM Exception).\n"
            + "• Vulkan-Headers & SPIRV-Headers (Khronos Group — Apache-2.0 / MIT Licenses).\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — MIT License) — x86-32 instruction decoder used by SKYRECOM-PE32-JIT.\n"
            + "• Clean-Room PE32 Loader & SKYRECOM-PE32-JIT ARM64 (SKYRECOM LE — GPLv3 License, zero embedded SKSE/Skyrim files): executes user-provided official skse_1_9_32.dll and .dll plugins from their game folder.",
            "Aviso: los componentes siguientes son proyectos independientes de sus respectivos autores, utilizados únicamente bajo sus licencias open-source. Sus autores no participaron, no patrocinan ni respaldan a SKYRECOM LE.\n\n"
            + "• PCRecomp (sp00nz) — Base de herramientas para recompilación estática (Licencia MIT; incluye blast / zlib de Mark Adler).\n"
            + "• MALVYR 9 & MALVYR Texture Engine (MTE) — Motor gráfico nativo Vulkan para Android/Mali TBDR, compilación paralela M9Async y transcodificación directa BCn → ASTC 4x4.\n"
            + "• SDL3 (Simple DirectMedia Layer 3 — Sam Lantinga y colaboradores) — Gestión de ventana, entrada y audio en Android (Licencia zlib).\n"
            + "• FAudio (Ethan Lee, Luigi Auriemma & MonoGame Team / FNA-XNA) — Reimplementación de XAudio2 / X3DAudio (Licencia zlib).\n"
            + "• FFmpeg — Decodificación de audio WMAv1/WMAv2/WMAPro mediante biblioteca dinámica (Licencia LGPLv2.1+, sin código GPL).\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws) — Soporte de controladores Vulkan personalizados en GPUs Adreno (Licencia BSD-2-Clause).\n"
            + "• libarchive (Tim Kientzle y colaboradores — Licencia BSD-2-Clause), XZ Utils / liblzma (Tukaani Project — Licencia 0BSD) & zlib (Licencia zlib) — Extracción clean-room de mods (.zip, .7z, .rar).\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz y colaboradores — Licencia GNU GPLv3) — Motor nativo ARM64 de compilación de animaciones y behaviors Nemesis / FNIS / Pandora para Skyrim LE.\n"
            + "• serde-hkx (SARDONYX — Licencias MIT / Apache-2.0) — Serialización y conversión nativa de archivos Havok HKX 32-bit LE.\n"
            + "• Microsoft STL (Microsoft Corporation y colaboradores — Licencia Apache-2.0 con LLVM Exception) — Runtime C++ estándar open-source (msvcp140) cargado bajo demanda para plugins SKSE compilados con MSVC.\n"
            + "• Android NDK (libc++_shared) — Biblioteca estándar C++ en Android (Licencia Apache-2.0 con LLVM Exception).\n"
            + "• Vulkan-Headers & SPIRV-Headers (Khronos Group — Licencias Apache-2.0 / MIT).\n"
            + "• Zydis (Zyantific / Florian Bernd & Joel Höner — Licencia MIT) — Decodificador x86-32 utilizado por SKYRECOM-PE32-JIT.\n"
            + "• Cargador Clean-Room PE32 y SKYRECOM-PE32-JIT ARM64 (SKYRECOM LE — Licencia GPLv3, cero archivos SKSE/Skyrim incluidos): ejecuta la DLL oficial skse_1_9_32.dll y plugins .dll proporcionados por el propio usuario en su carpeta del juego.",
            "Примечание: перечисленные ниже компоненты являются независимыми проектами их авторов и используются исключительно под их open-source лицензиями. Их авторы не участвовали, не спонсируют и не одобряют SKYRECOM LE.\n\n"
            + "• PCRecomp (sp00nz) — Инструментарий для статической рекомпиляции (лицензия MIT; включает blast / zlib от Марка Адлера).\n"
            + "• MALVYR 9 & MALVYR Texture Engine (MTE) — Нативный Vulkan-движок для Android/Mali TBDR, параллельная компиляция M9Async и прямое перекодирование BCn → ASTC 4x4.\n"
            + "• SDL3 (Simple DirectMedia Layer 3 — Сэм Лантинга и участники) — Управление окном, вводом и звуком на Android (лицензия zlib).\n"
            + "• FAudio (Итан Ли, Луиджи Ауриемма и MonoGame Team / FNA-XNA) — Реализация XAudio2 / X3DAudio (лицензия zlib).\n"
            + "• FFmpeg — Декодирование звука WMAv1/WMAv2/WMAPro через динамическую библиотеку (лицензия LGPLv2.1+, без GPL-кода).\n"
            + "• libadrenotools & linkernsbypass (Billy Laws / Bylaws) — Поддержка сторонних Vulkan-драйверов на GPU Adreno (лицензия BSD-2-Clause).\n"
            + "• libarchive (Тим Кинтцле и участники — BSD-2-Clause), XZ Utils / liblzma (Tukaani Project — 0BSD) и zlib (zlib) — Clean-room распаковка модов (.zip, .7z, .rar).\n"
            + "• Epimetheus & Pandora Behaviour Engine+ (Monitor144hz и участники — GNU GPLv3) — Нативный ARM64-компилятор анимаций и behaviors Nemesis / FNIS / Pandora для Skyrim LE.\n"
            + "• serde-hkx (SARDONYX — MIT / Apache-2.0) — Нативная сериализация и конвертация 32-bit LE Havok HKX.\n"
            + "• Microsoft STL (Microsoft Corporation и участники — Apache-2.0 с LLVM Exception) — Open-source стандартная библиотека C++ (msvcp140), загружаемая по требованию для SKSE-плагинов, собранных в MSVC.\n"
            + "• Android NDK (libc++_shared) — Стандартная библиотека C++ на Android (Apache-2.0 с LLVM Exception).\n"
            + "• Vulkan-Headers & SPIRV-Headers (Khronos Group — лицензии Apache-2.0 / MIT).\n"
            + "• Zydis (Zyantific / Флориан Бернд и Йоэль Хёнер — лицензия MIT) — Декодер x86-32 для SKYRECOM-PE32-JIT.\n"
            + "• Clean-Room загрузчик PE32 и SKYRECOM-PE32-JIT ARM64 (SKYRECOM LE — GPLv3, без встроенных файлов SKSE/Skyrim): запускает официальную skse_1_9_32.dll и .dll плагины пользователя из папки игры.");

        add("Referências públicas independentes estudadas durante a pesquisa técnica (sem participação ou afiliação de seus autores):\n\n"
            + "• sc2-android-recomp (elkir0/sc2-android-recomp) — Referência de estudo para recompilação estática no Android.\n"
            + "• nfsu2-recompiled (codepdbh/nfsu2-recompiled) — Referência de estudo sobre limitações e correções de pipeline no PCRecomp.\n"
            + "• Xenia Canary — Referência de estudo para recompilação estática, pipeline de shaders e pós-processamento.\n"
            + "• Winlator Mali (Fcharan/WinMali-Dev) — Referência de estudo para GPUs Arm Mali, BCN e controles virtuais.\n"
            + "• bionic-vulkan-wrapper (incluindo bcdec por Sergii \"iOrange\" Kudlai) — Referência técnica de wrapper Vulkan e validação de texturas BCN.\n"
            + "• ModSanity — Referência de estudo conceitual (clean-room, sem código copiado) para arquitetura de gerenciador de mods do Skyrim e instalador FOMOD (ModuleConfig.xml / info.xml).\n"
            + "• SKSE 1.7.3 (Ian Patterson, Stephen Abel e equipe SKSE) & SkyUI (schlangster) — Referência de especificação ABI/Scaleform/Papyrus para camada de compatibilidade clean-room.\n"
            + "• Ferramentas de análise e build no host (fora do APK): Ghidra (NSA), LLVM/Clang/Android NDK, Slang, Capstone, Unicorn Engine (apenas testes diferenciais no PC), pefile e pyelftools.",
            "Independent public references studied during technical research (no participation or affiliation by their authors):\n\n"
            + "• sc2-android-recomp (elkir0/sc2-android-recomp) — Study reference for static recompilation on Android.\n"
            + "• nfsu2-recompiled (codepdbh/nfsu2-recompiled) — Study reference on PCRecomp pipeline limitations and fixes.\n"
            + "• Xenia Canary — Study reference for static recompilation, shader pipelines, and post-processing.\n"
            + "• Winlator Mali (Fcharan/WinMali-Dev) — Study reference for Arm Mali GPUs, BCN, and virtual controls.\n"
            + "• bionic-vulkan-wrapper (including bcdec by Sergii \"iOrange\" Kudlai) — Technical reference for Vulkan wrappers and BCN texture validation.\n"
            + "• ModSanity — Conceptual study reference (clean-room, no copied code) for Skyrim mod manager architecture and FOMOD installer (ModuleConfig.xml / info.xml).\n"
            + "• SKSE 1.7.3 (Ian Patterson, Stephen Abel, and SKSE team) & SkyUI (schlangster) — ABI/Scaleform/Papyrus specification reference for the clean-room compatibility layer.\n"
            + "• Host-side analysis & build tools (outside APK): Ghidra (NSA), LLVM/Clang/Android NDK, Slang, Capstone, Unicorn Engine (PC differential testing only), pefile, and pyelftools.",
            "Referencias públicas independientes estudiadas durante la investigación técnica (sin participación ni afiliación de sus autores):\n\n"
            + "• sc2-android-recomp (elkir0/sc2-android-recomp) — Referencia de estudio para recompilación estática en Android.\n"
            + "• nfsu2-recompiled (codepdbh/nfsu2-recompiled) — Referencia de estudio sobre limitaciones y correcciones de pipeline en PCRecomp.\n"
            + "• Xenia Canary — Referencia de estudio para recompilación estática, pipeline de shaders y posprocesado.\n"
            + "• Winlator Mali (Fcharan/WinMali-Dev) — Referencia de estudio para GPUs Arm Mali, BCN y controles virtuales.\n"
            + "• bionic-vulkan-wrapper (incluyendo bcdec de Sergii \"iOrange\" Kudlai) — Referencia técnica de wrapper Vulkan y validación de texturas BCN.\n"
            + "• ModSanity — Referencia de estudio conceptual (clean-room, sin código copiado) para arquitectura de gestor de mods de Skyrim e instalador FOMOD (ModuleConfig.xml / info.xml).\n"
            + "• SKSE 1.7.3 (Ian Patterson, Stephen Abel y equipo SKSE) y SkyUI (schlangster) — Referencia de especificación ABI/Scaleform/Papyrus para la capa de compatibilidad clean-room.\n"
            + "• Herramientas de análisis y compilación en host (fuera del APK): Ghidra (NSA), LLVM/Clang/Android NDK, Slang, Capstone, Unicorn Engine (solo pruebas diferenciales en PC), pefile y pyelftools.",
            "Независимые публичные источники, изученные в ходе технического исследования (без участия и аффилированности их авторов):\n\n"
            + "• sc2-android-recomp (elkir0/sc2-android-recomp) — Исследовательский ориентир по статической рекомпиляции на Android.\n"
            + "• nfsu2-recompiled (codepdbh/nfsu2-recompiled) — Исследовательский ориентир по ограничениям и исправлениям конвейера PCRecomp.\n"
            + "• Xenia Canary — Исследовательский ориентир по статической рекомпиляции, шейдерным конвейерам и постобработке.\n"
            + "• Winlator Mali (Fcharan/WinMali-Dev) — Исследовательский ориентир для GPU Arm Mali, BCN и виртуального управления.\n"
            + "• bionic-vulkan-wrapper (включая bcdec от Сергея «iOrange» Кудлая) — Технический ориентир по Vulkan-обёрткам и валидации BCN-текстур.\n"
            + "• ModSanity — Концептуальный ориентир (clean-room, без копирования кода) для архитектуры менеджера модов Skyrim и установщика FOMOD (ModuleConfig.xml / info.xml).\n"
            + "• SKSE 1.7.3 (Иэн Паттерсон, Стивен Эйбел и команда SKSE) и SkyUI (schlangster) — Спецификация ABI/Scaleform/Papyrus для clean-room слоя совместимости.\n"
            + "• Инструменты анализа и сборки на ПК (вне APK): Ghidra (NSA), LLVM/Clang/Android NDK, Slang, Capstone, Unicorn Engine (только дифференциальные тесты на ПК), pefile и pyelftools.");

        /* ==================== MSR, PRINT SCREEN & FREE F-KEYS ==================== */
        add("Super Resolução (MSR)",
            "Super Resolution (MSR)",
            "Super Resolución (MSR)",
            "Супер-разрешение (MSR)");
        add("Equilibrado", "Balanced", "Equilibrado", "Баланс");
        add("Qualidade", "Quality", "Calidad", "Качество");
        add("Upscaling FP16 em 1 passada para mobile — melhora bordas, cenário e legendas em resoluções menores",
            "1-pass mobile FP16 upscaling — sharpens edges, world detail and subtitles at lower resolutions",
            "Escalado FP16 móvil en 1 pasada — mejora bordes, escenario y subtítulos en resoluciones menores",
            "Однопроходный мобильный FP16-апскейлинг — улучшает чёткость границ, мира и субтитров на низких разрешениях");
        add("Upscaling FP16 em 1 passada para bordas e legendas mais nítidas em resoluções menores.",
            "1-pass FP16 upscaling for sharper edges and subtitles at lower resolutions.",
            "Escalado FP16 en 1 pasada para bordes y subtítulos más nítidos en resoluciones menores.",
            "Однопроходный FP16-апскейлинг для более чётких границ и субтитров на низких разрешениях.");
        add("Intensidade da nitidez integrada ao MSR (zero custo extra)",
            "MSR integrated sharpening strength (zero extra cost)",
            "Intensidad de nitidez integrada en MSR (sin costo extra)",
            "Сила встроенной резкости MSR (без доп. нагрузки)");
        add("Desativado com MSR ativo",
            "Disabled while MSR is active",
            "Desactivado con MSR activo",
            "Отключено при активном MSR");
        add("FXAA disponível — SMAA desativado com MSR ativo",
            "FXAA available — SMAA disabled while MSR is active",
            "FXAA disponible — SMAA desactivado con MSR activo",
            "FXAA доступен — SMAA отключён при активном MSR");
        add("SMAA desativado com MSR ativo (FXAA continua disponível).",
            "SMAA disabled while MSR is active (FXAA remains available).",
            "SMAA desactivado con MSR activo (FXAA sigue disponible).",
            "SMAA отключён при активном MSR (FXAA остаётся доступным).");
        add("Capturar Tela (Print)",
            "Take Screenshot (Print)",
            "Capturar Pantalla (Print)",
            "Снимок экрана (Print)");
        add("Print (Captura)",
            "Print (Screenshot)",
            "Print (Captura)",
            "Print (Скриншот)");
        add("Captura salva em Pictures/SKYRECOM LE",
            "Screenshot saved to Pictures/SKYRECOM LE",
            "Captura guardada en Pictures/SKYRECOM LE",
            "Скриншот сохранён в Pictures/SKYRECOM LE");
        add("Falha ao capturar tela.",
            "Failed to capture screenshot.",
            "Error al capturar pantalla.",
            "Не удалось сделать скриншот.");
        add("Usa o sistema nativo de QuickSave / QuickLoad do Skyrim. A captura de tela salva uma imagem limpa em Pictures/SKYRECOM LE sem os controles na tela.",
            "Uses Skyrim's native QuickSave / QuickLoad system. Screenshot saves a clean image to Pictures/SKYRECOM LE without on-screen controls.",
            "Usa el sistema nativo de QuickSave / QuickLoad de Skyrim. La captura guarda una imagen limpia en Pictures/SKYRECOM LE sin controles en pantalla.",
            "Использует встроенную систему QuickSave / QuickLoad в Skyrim. Скриншот сохраняет чистое изображение в Pictures/SKYRECOM LE без экранных кнопок.");
        add("Tecla F1 (Mod)",  "Key F1 (Mod)",  "Tecla F1 (Mod)",  "Клавиша F1 (Мод)");
        add("Tecla F2 (Mod)",  "Key F2 (Mod)",  "Tecla F2 (Mod)",  "Клавиша F2 (Мод)");
        add("Tecla F3 (Mod)",  "Key F3 (Mod)",  "Tecla F3 (Mod)",  "Клавиша F3 (Мод)");
        add("Tecla F4 (Mod)",  "Key F4 (Mod)",  "Tecla F4 (Mod)",  "Клавиша F4 (Мод)");
        add("Tecla F6 (Mod)",  "Key F6 (Mod)",  "Tecla F6 (Mod)",  "Клавиша F6 (Мод)");
        add("Tecla F7 (Mod)",  "Key F7 (Mod)",  "Tecla F7 (Mod)",  "Клавиша F7 (Мод)");
        add("Tecla F8 (Mod)",  "Key F8 (Mod)",  "Tecla F8 (Mod)",  "Клавиша F8 (Мод)");
        add("Tecla F10 (Mod)", "Key F10 (Mod)", "Tecla F10 (Mod)", "Клавиша F10 (Мод)");
        add("Tecla F11 (Mod)", "Key F11 (Mod)", "Tecla F11 (Mod)", "Клавиша F11 (Мод)");
        add("Tecla F12 (Mod)", "Key F12 (Mod)", "Tecla F12 (Mod)", "Клавиша F12 (Мод)");
        add("Sempre Exibir Botão Virtual Console",
            "Always Show Virtual Console Button",
            "Mostrar Siempre Botón Virtual de Consola",
            "Всегда показывать виртуальную кнопку консоли");
        add("Mantém o botão virtual do Console (~) sempre visível na tela mesmo com controle físico conectado",
            "Keeps the virtual Console (~) button visible on screen even when a physical controller is connected",
            "Mantiene el botón virtual de Consola (~) siempre visible en pantalla incluso con mando físico conectado",
            "Оставляет виртуальную кнопку Консоли (~) видимой на экране даже при подключённом физическом геймпаде");

        /* ==================== BEHAVIOR ENGINE / ANIMATIONS TAB ==================== */
        add("Animações", "Animations", "Animaciones", "Анимации");
        add("Gerar Animações", "Generate Animations", "Generar Animaciones", "Сгенерировать анимации");
        add("⚡ Gerar Animações", "⚡ Generate Animations", "⚡ Generar Animaciones", "⚡ Сгенерировать");
        add("Gerando...", "Generating...", "Generando...", "Генерация...");
        add("Re-escanear", "Rescan", "Reescanear", "Пересканировать");
        add("Motor nativo indisponível", "Native engine unavailable", "Motor nativo no disponible", "Нативный движок недоступен");
        add("Compilando Animações LE 32-bit...", "Compiling LE 32-bit Animations...", "Compilando Animaciones LE 32-bit...", "Компиляция анимаций LE 32-bit...");
        add("Última geração falhou", "Last generation failed", "Última generación fallida", "Последняя генерация не удалась");
        add("Atualização de animações pendente", "Animation update pending", "Actualización de animaciones pendiente", "Требуется обновление анимаций");
        add("Mods de animação foram alterados. Toque em Gerar Animações para compilar os behaviors LE.",
            "Animation mods changed. Tap Generate Animations to compile LE behaviors.",
            "Los mods de animación cambiaron. Toca Generar Animaciones para compilar los behaviors LE.",
            "Моды анимаций изменились. Нажмите «Сгенерировать анимации» для компиляции behaviors LE.");
        add("Animações atualizadas e ativas", "Animations up to date & active", "Animaciones actualizadas y activas", "Анимации актуальны и активны");
        add("Gerador Nativo (Nemesis + FNIS + Pandora)", "Native Generator (Nemesis + FNIS + Pandora)", "Generador Nativo (Nemesis + FNIS + Pandora)", "Нативный генератор (Nemesis + FNIS + Pandora)");
        add("Compila comportamentos 100% no celular em formato Skyrim LE 32-bit.",
            "Compiles behaviors 100% on-device in Skyrim LE 32-bit format.",
            "Compila comportamientos 100% en el dispositivo en formato Skyrim LE 32-bit.",
            "Компилирует поведения 100% на устройстве в формате Skyrim LE 32-bit.");
        add("PATCHES INSTALADOS (NEMESIS / PANDORA)", "INSTALLED PATCHES (NEMESIS / PANDORA)", "PARCHES INSTALADOS (NEMESIS / PANDORA)", "УСТАНОВЛЕННЫЕ ПАТЧИ (NEMESIS / PANDORA)");
        add("LISTAS FNIS DETECTADAS (AUTOMÁTICO)", "DETECTED FNIS LISTS (AUTOMATIC)", "LISTAS FNIS DETECTADAS (AUTOMÁTICO)", "НАЙДЕННЫЕ СПИСКИ FNIS (АВТО)");
        add("PATCHES BASE DO MOTOR", "CORE ENGINE PATCHES", "PARCHES BASE DEL MOTOR", "БАЗОВЫЕ ПАТЧИ ДВИЖКА");
        add("PATCHES OPCIONAIS DO MOTOR", "OPTIONAL ENGINE PATCHES", "PARCHES OPCIONALES DEL MOTOR", "ДОПОЛНИТЕЛЬНЫЕ ПАТЧИ ДВИЖКА");
        add("● PENDENTE", "● PENDING", "● PENDIENTE", "● ОЖИДАЕТ");
        add("Opcional • Para TK Dodge, Ultimate Combat ou Coeus",
            "Optional • For TK Dodge, Ultimate Combat or Coeus",
            "Opcional • Para TK Dodge, Ultimate Combat o Coeus",
            "Необязательно • Для TK Dodge, Ultimate Combat или Coeus");
        add("Opcional • Patch de compatibilidade do motor",
            "Optional • Engine compatibility patch",
            "Opcional • Parche de compatibilidad del motor",
            "Необязательно • Патч совместимости движка");
        add("Novo / alterado • Pendente de geração",
            "New / changed • Pending generation",
            "Nuevo / cambiado • Pendiente de generación",
            "Новый / изменён • Требуется генерация");
        add("Pronto • Compilado na última geração",
            "Ready • Compiled in last run",
            "Listo • Compilado en la última generación",
            "Готово • Скомпилировано при последнем запуске");
        add(" • Obrigatório", " • Required", " • Obligatorio", " • Обязательно");
        add("Nenhum mod de animação (Nemesis/FNIS/Pandora) detectado em Data/ ainda.\nInstale mods como MCO, TK Dodge, FNIS Spells ou Rhea normalmente pela aba Mods — eles aparecerão aqui automaticamente.",
            "No animation mods (Nemesis/FNIS/Pandora) detected in Data/ yet.\nInstall mods like MCO, TK Dodge, FNIS Spells or Rhea normally via the Mods tab — they will appear here automatically.",
            "Aún no se detectaron mods de animación (Nemesis/FNIS/Pandora) en Data/.\nInstala mods como MCO, TK Dodge, FNIS Spells o Rhea normalmente en la pestaña Mods — aparecerán aquí automáticamente.",
            "Моды анимаций (Nemesis/FNIS/Pandora) в Data/ пока не найдены.\nУстановите моды вроде MCO, TK Dodge, FNIS Spells или Rhea во вкладке «Моды» — они появятся здесь автоматически.");
        add("Mod de animações instalado: ", "Animation mod installed: ", "Mod de animaciones instalado: ", "Установлен мод анимаций: ");
        add(" — abra a aba Animações e toque em Gerar!", " — open the Animations tab and tap Generate!", " — abre la pestaña Animaciones y toca Generar!", " — откройте вкладку «Анимации» и нажмите «Сгенерировать»!");
        add("Motor nativo de animações indisponível neste APK.",
            "Native animation engine unavailable in this APK.",
            "Motor nativo de animaciones no disponible en este APK.",
            "Нативный движок анимаций недоступен в этом APK.");
        add("Iniciando motor nativo Epimetheus LE...",
            "Starting native Epimetheus LE engine...",
            "Iniciando motor nativo Epimetheus LE...",
            "Запуск нативного движка Epimetheus LE...");
        add("Animações geradas com sucesso!",
            "Animations generated successfully!",
            "¡Animaciones generadas con éxito!",
            "Анимации успешно сгенерированы!");
        add("Animações compiladas! ",
            "Animations compiled! ",
            "¡Animaciones compiladas! ",
            "Анимации скомпилированы! ");
        add(" arquivos .hkx LE instalados.",
            " LE .hkx files installed.",
            " archivos .hkx LE instalados.",
            " файлов .hkx LE установлено.");
        add("Erro desconhecido.",
            "Unknown error.",
            "Error desconocido.",
            "Неизвестная ошибка.");
        add("Falha ao gerar animações: ",
            "Failed to generate animations: ",
            "Error al generar animaciones: ",
            "Ошибка генерации анимаций: ");
        add("Configure primeiro uma pasta válida do Skyrim LE para gerenciar animações (Nemesis / FNIS / Pandora).",
            "Configure a valid Skyrim LE folder first to manage animations (Nemesis / FNIS / Pandora).",
            "Configura primero una carpeta válida de Skyrim LE para gestionar animaciones (Nemesis / FNIS / Pandora).",
            "Сначала выберите корректную папку Skyrim LE для управления анимациями (Nemesis / FNIS / Pandora).");
        add("Os binários ARM64 do Epimetheus não foram encontrados neste APK.",
            "Epimetheus ARM64 binaries were not found in this APK.",
            "Los binarios ARM64 de Epimetheus no se encontraron en este APK.",
            "Бинарные файлы Epimetheus ARM64 не найдены в этом APK.");
        add(" arquivos .hkx LE compilados • ",
            " LE .hkx files compiled • ",
            " archivos .hkx LE compilados • ",
            " файлов .hkx LE скомпилировано • ");
        add(" • Epimetheus Output ativo no final da lista",
            " • Epimetheus Output active at bottom of load order",
            " • Epimetheus Output activo al final de la lista",
            " • Epimetheus Output активен в конце списка");
        add("Escaneando patches Nemesis, Pandora e listas FNIS em Data/...",
            "Scanning Nemesis, Pandora patches and FNIS lists in Data/...",
            "Escaneando parches Nemesis, Pandora y listas FNIS en Data/...",
            "Сканирование патчей Nemesis, Pandora и списков FNIS в Data/...");
        add("Erro ao escanear: ",
            "Scan error: ",
            "Error al escanear: ",
            "Ошибка сканирования: ");
        add("Extraindo templates base de comportamento (1ª execução)...",
            "Extracting base behavior templates (first run)...",
            "Extrayendo plantillas base de comportamiento (1ª ejecución)...",
            "Распаковка базовых шаблонов поведения (первый запуск)...");
        add("Preparando templates de animação a partir dos BSAs do seu Skyrim LE...",
            "Preparing animation templates from your Skyrim LE BSAs...",
            "Preparando plantillas de animación desde los BSA de tu Skyrim LE...",
            "Подготовка шаблонов анимаций из BSA вашей копии Skyrim LE...");
        add("Pasta do Skyrim LE não configurada.",
            "Skyrim LE folder not configured.",
            "Carpeta de Skyrim LE no configurada.",
            "Папка Skyrim LE не настроена.");
        add("Binários nativos do Gerador de Animações não encontrados neste APK.",
            "Native Animation Generator binaries not found in this APK.",
            "Binarios nativos del Generador de Animaciones no encontrados en este APK.",
            "Нативные бинарные файлы генератора анимаций не найдены в этом APK.");
        add("Binários nativos do Gerador de Animações não encontrados.",
            "Native Animation Generator binaries not found.",
            "Binarios nativos del Generador de Animaciones no encontrados.",
            "Нативные бинарные файлы генератора анимаций не найдены.");
        add("Preparando Data/ (removendo saída anterior)...",
            "Preparing Data/ (removing previous output)...",
            "Preparando Data/ (eliminando salida anterior)...",
            "Подготовка Data/ (удаление предыдущего вывода)...");
        add("Instalando saída compilada no Gerenciador de Mods...",
            "Installing compiled output into Mod Manager...",
            "Instalando salida compilada en el Gestor de Mods...",
            "Установка скомпилированного вывода в Менеджер модов...");
        add("Aplicando: ",
            "Applying: ",
            "Aplicando: ",
            "Применение: ");
        add("Concluído! ",
            "Done! ",
            "¡Listo! ",
            "Готово! ");
        add(" arquivos .hkx gerados.",
            " .hkx files generated.",
            " archivos .hkx generados.",
            " файлов .hkx сгенерировано.");
        add("Erro desconhecido durante a geração de animações.",
            "Unknown error during animation generation.",
            "Error desconocido durante la generación de animaciones.",
            "Неизвестная ошибка при генерации анимаций.");
        add("Diretório READY-TO-TEST não encontrado após compilação.",
            "READY-TO-TEST directory not found after compilation.",
            "Directorio READY-TO-TEST no encontrado tras la compilación.",
            "Каталог READY-TO-TEST не найден после компиляции.");
        add("Dica: animações OAR / FNIS AA (como estilos de arma do XPMSE ou MCO) precisam do plugin SKSE Themis (OAR para LE) ativo para trocar animações em jogo.",
            "Tip: OAR / FNIS AA animations (such as XPMSE weapon styles or MCO) require the Themis (OAR for LE) SKSE plugin enabled to swap animations in-game.",
            "Consejo: las animaciones OAR / FNIS AA (como estilos de armas de XPMSE o MCO) requieren el plugin SKSE Themis (OAR para LE) activo para cambiar animaciones en el juego.",
            "Совет: для работы анимаций OAR / FNIS AA (например, стилей оружия XPMSE или MCO) в игре необходим активный SKSE-плагин Themis (OAR для LE).");
    }

    private static void add(String pt, String en, String es, String ru) {
        EN.put(pt, en);
        ES.put(pt, es);
        RU.put(pt, ru);
        String lo = pt.toLowerCase(java.util.Locale.ROOT);
        if (!EN_CI.containsKey(lo)) EN_CI.put(lo, en);
        if (!ES_CI.containsKey(lo)) ES_CI.put(lo, es);
        if (!RU_CI.containsKey(lo)) RU_CI.put(lo, ru);
    }

    public static String getCode(Context ctx) {
        if (ctx == null) return PT_BR;
        SharedPreferences sp = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String c = sp.getString(KEY_LANG, PT_BR);
        if (EN_US.equals(c) || ES_ES.equals(c) || RU_RU.equals(c)) return c;
        return PT_BR;
    }

    public static void setCode(Context ctx, String code) {
        if (ctx == null) return;
        String safe = (EN_US.equals(code) || ES_ES.equals(code) || RU_RU.equals(code)) ? code : PT_BR;
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit().putString(KEY_LANG, safe).apply();
    }

    public static String t(Context ctx, String ptKey) {
        if (ptKey == null || ptKey.isEmpty()) return "";
        String code = getCode(ctx);
        if (PT_BR.equals(code)) return ptKey;
        Map<String, String> exact = EN_US.equals(code) ? EN : (ES_ES.equals(code) ? ES : RU);
        String v = exact.get(ptKey);
        if (v != null) return v;
        Map<String, String> ci = EN_US.equals(code) ? EN_CI : (ES_ES.equals(code) ? ES_CI : RU_CI);
        v = ci.get(ptKey.toLowerCase(java.util.Locale.ROOT));
        return v != null ? v : ptKey;
    }

    public static String[] arr(Context ctx, String... ptKeys) {
        String[] out = new String[ptKeys.length];
        for (int i = 0; i < ptKeys.length; i++) out[i] = t(ctx, ptKeys[i]);
        return out;
    }
}
