const angka = [1,2,3,4,5];
const genap = angka.filter(n => n % 2 === 0);
const kali = angka.map(n => n * 10);
const total = angka.reduce((a,b) => a+b, 0);
console.log(genap.length);
console.log(kali[2]);
console.log(total);
