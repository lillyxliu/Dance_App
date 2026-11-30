c++ server
cd C:\Users\lilly\ClionProjects_DSA\dance_app\build\server
$env:PORT = "8000"
$env:DANCE_API_KEY = "dev-key"
$env:DANCE_MODELS_DIR = "C:\Users\lilly\ClionProjects_DSA\dance_app\models"
.\DanceServer.exe

webpage
cd C:\Users\lilly\ClionProjects_DSA\dance_app\web
python -m http.server 8080