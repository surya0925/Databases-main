const express = require('express');
const bodyParser = require('body-parser');
const session = require('express-session');
const { Pool } = require('pg');
require('dotenv').config();

// Global variable to store database credentials
let dbConfig = null;
let pool = null;

const app = express();
const port = 3000;

// Check for environment variables
if (process.env.DB_HOST && process.env.DB_PORT && process.env.DB_NAME && process.env.DB_USER && process.env.DB_PASSWORD) {
    dbConfig = {
        host: process.env.DB_HOST,
        port: parseInt(process.env.DB_PORT),
        database: process.env.DB_NAME,
        user: process.env.DB_USER,
        password: process.env.DB_PASSWORD
    };
    pool = new Pool(dbConfig);
    console.log("Database configured via environment variables.");
}

app.use(bodyParser.urlencoded({ extended: true }));
app.use(express.static('public')); // For CSS/Images if needed
app.set('view engine', 'ejs');

app.use(session({
    secret: 'your_secret_key',
    resave: false,
    saveUninitialized: true,
}));

function isAuthenticated(req, res, next) {
    // TODO: Implement authentication check
    if(req.session.user){
        return next();
    }
    return res.status(403).send("Dude.... you didnt login yet");
}

function isInstructor(req, res, next) {
    // TODO: Implement check for instructor role
    if(req.session.user && req.session.user.role=='instructor'){
        return next();
    }
    return res.status(403).send("Dude.... you are not an instructor");
}

// Function to get or initialize the pool
function getPool() {
    if (!pool && dbConfig) {
        pool = new Pool(dbConfig);
    }
    return pool;
}

// Route to serve the credentials form
// Route to serve the credentials form - DEPRECATED
// app.get('/', (req, res) => {
//     if (dbConfig) {
//         res.redirect('/login');
//     } else {
//         res.render('credentials');
//     }
// });

app.get('/', (req, res) => {
    res.redirect('/login');
});

// Route to handle credentials submission - DEPRECATED
// app.post('/set-credentials', (req, res) => {
//     ...
// });


app.get('/login', (req, res) => {
    // if (req.session.user) {
    //     if (req.session.user.role === 'student') {
    //         return res.redirect('/student/dashboard');
    //     }
    //     if (req.session.user.role === 'instructor') {
    //         return res.redirect('/instructor/dashboard');
    //     }
    // }
    res.render('login');
});

// TODO: Implement user login logic
// 1. Check credentials in Users table
// 2. Set session user
// 3. Redirect to appropriate dashboard based on role
app.post('/login', async (req, res) => {
    const {username,password}=req.body;
    try{
        const result= await pool.query(
            'select * from users where username=$1 and password=$2',[username,password]
        );
        if(result.rows.length == 0){
            return res.status(401).render('login', {
                error: 'Invalid username or password',
                username
            });
        }
        const user=result.rows[0];
        req.session.user={
            id:user.user_id,
            role:user.role,
            full_name:user.full_name
        }
        if(user.role=='student'){
            res.redirect('/student/dashboard');
        }
        if(user.role=='instructor'){
            res.redirect('/instructor/dashboard');
        }
    }catch(err){
        console.error(err);
        res.status(500).send("Database error");
    }
});

app.get('/logout', (req, res) => {
    req.session.destroy();
    res.redirect('/');
});


// TODO: Render student dashboard
// 1. Fetch registered courses for the student
// 2. Fetch all available courses (exclude registered ones)
// 3. Calculate total credits
app.get('/student/dashboard', isAuthenticated, async (req, res) => {
    try{
        const studentId=req.session.user.id;

        const registered= await pool.query(
            'select * from registrations r join courses c on r.course_id=c.course_id where r.student_id=$1',[studentId]
        );
        const available= await pool.query(
            'select * from courses cou where cou.course_id not in (select c.course_id from registrations r join courses c on r.course_id=c.course_id where r.student_id=$1)',[studentId]
        );
        var credits=0;
        registered.rows.forEach(course => {
            credits+=course.credits;
        });
        res.render('student_dashboard',{
            registered: registered.rows,
            available: available.rows,
            regStatusMsg:req.query.regStatusMsg,
            regStatusType:req.query.regStatusType,
            creditsRegistered:credits
        })
    }catch(err){
        console.error(err);
        res.status(500).send("Database error");
    }
});

// TODO: Implement registration logic
// 1. Check if course exists
// 2. Check for Slot Clash (Cannot register for same slot twice)
// 3. Check Credit Limit (Max 24 credits)
// 4. Check Course Capacity (Optional)
// 5. Insert into Registrations table
app.post('/student/register', isAuthenticated, async (req, res) => {
    try {
        const studentId=req.session.user.id;
        const {course_id}=req.body;

        // course exists
        const courseExists= await pool.query(
            'select * from courses where course_id=$1',[course_id]
        );
        if(courseExists.rows.length == 0){
            return res.redirect(
                '/student/dashboard?regStatusMsg=Dude.... course doesnt exixts &regStatusType=error'
            )
        }

        // check course is already registered
        const courseAlreadyRegistered=await pool.query(
            'select * from registrations r join courses c on r.course_id=c.course_id where r.student_id=$1 and r.course_id=$2',[studentId,course_id]
        );
        if(courseAlreadyRegistered.rows.length !=0){
            return res.redirect(
                '/student/dashboard?regStatusMsg=Dude.... you already registered to this course &regStatusType=error'
            )
        }

        const slotClash=await pool.query(
            'select slot from courses where course_id=$1 and slot not in (select slot from registrations r join courses c on r.course_id=c.course_id where r.student_id=$2)',[course_id,studentId]
        );
        if(slotClash.rows.length == 0){
            return res.redirect(
                '/student/dashboard?regStatusMsg=Slot clash Dude.... &regStatusType=error'
            )
        }
        // credit limit;
        var credits=0;
        const registered= await pool.query(
            'select * from registrations r join courses c on r.course_id=c.course_id where r.student_id=$1',[studentId]
        );
        registered.rows.forEach(course => {
            credits+=course.credits;
        });
        
        if(credits+courseExists.rows[0].credits > 24){
            return res.redirect(
                '/student/dashboard?regStatusMsg=Dude.... you cannot do more than 24 credits without instructor permission&regStatusType=error'
            )
        }
        // check capacity later 

        // insert into registration 
        const register=await pool.query(
            'insert into registrations(student_id,course_id,status) values($1,$2,\'success\')',[studentId,course_id]
        );
        return res.redirect(
            '/student/dashboard?regStatusMsg=Dude.... registration successful &regStatusType=success'
        )


    } catch (err) {
        console.error(err);
        return res.redirect(
            '/student/dashboard?regStatusMsg=Dude.... registration failed &regStatusType=error'
        )
    }
});

// TODO: Implement drop logic
// 1. Delete from Registrations table
app.post('/student/drop', isAuthenticated, async (req, res) => {
    try {
        const studentId=req.session.user.id;
        const {course_id}=req.body;

        // course exists
        const courseExists= await pool.query(
            'select * from courses where course_id=$1',[course_id]
        );
        if(courseExists.rows.length == 0){
            return res.redirect(
                '/student/dashboard?regStatusMsg=Dude.... course doesnt exixts &regStatusType=error'
            )
        }

        // check registered 
        const courseAlreadyRegistered=await pool.query(
            'select * from registrations r join courses c on r.course_id=c.course_id where r.student_id=$1 and r.course_id=$2',[studentId,course_id]
        );
        if(courseAlreadyRegistered.rows.length ==0){
            return res.redirect(
                '/student/dashboard?regStatusMsg=Dude.... you didnt even register to this course &regStatusType=error'
            )
        }

        //drop
        const register=await pool.query(
            'delete from registrations where student_id=$1 and course_id=$2',[studentId,course_id]
        );
        return res.redirect(
            '/student/dashboard?regStatusMsg=Dude.... dropped the course &regStatusType=success'
        )

    } catch (err) {
        console.error(err);
        return res.redirect(
            '/student/dashboard?regStatusMsg=Dude.... couldnt drop the course &regStatusType=error'
        )
    }
});

// TODO: Render instructor dashboard
// 1. Fetch courses taught by this instructor
app.get('/instructor/dashboard', isAuthenticated, isInstructor, async (req, res) => {
    try {
        const instructorId=req.session.user.id;
        const coursesTaken= await pool.query(
            'select * from courses where instructor_id=$1',[instructorId]
        );
        res.render('instructor_dashboard',{
            courses: coursesTaken.rows
        });
    } catch (error) {
        console.error(err);
        res.status(500).send("couldnt fetch instructor");
    }
    
});

// TODO: Show students enrolled in a specific course
// 1. Verify instructor owns the course
// 2. Fetch enrolled students
app.get('/instructor/course/:id', isAuthenticated, isInstructor, async (req, res) => {
    try {
        const courseId=req.params.id;
        const studentsRegistered=await pool.query(
            'select r.student_id,u.username,u.full_name,r.course_id from registrations r join users u on r.student_id=u.user_id where r.course_id=$1',[courseId]
        );
        res.render('instructor_course',{
            students:studentsRegistered.rows,
            courseId:courseId,
            regStatusMsg:req.query.regStatusMsg,
            regStatusType:req.query.regStatusType
        })

    } catch (err) {
        console.error(err);
        res.status(500).send("couldnt fetch instructors course");
    }
});


// TODO: Implement manual student addition
// 1. Check if student exists
// 2. Check if already enrolled
// 3. Check Credit Limit (If exceeded, allow but show WARNING)
// 4. Insert into Registrations
app.post('/instructor/add-student', isAuthenticated, isInstructor, async (req, res) => {
    try {
        const{username,course_id}=req.body;
        var student_id;
        // student exists?
        const studentExists=await pool.query(
            'select * from users where username=$1 and role=$2',[username,'student']
        );
        if(studentExists.rows.length==0){
            return res.redirect(
                `/instructor/course/${course_id}?regStatusMsg=Dude.... student doesnt exist&regStatusType=error`
            );
        }
        student_id=studentExists.rows[0].user_id;

        // course exists
        const courseExists= await pool.query(
            'select * from courses where course_id=$1',[course_id]
        );
        if(courseExists.rows.length == 0){
            return res.redirect(
                `/instructor/course/${course_id}?regStatusMsg=Dude.... course doesnt exists&regStatusType=error`
            )
        }

        // already enrolled
        const alreadyEnrolled=await pool.query(
            'select * from registrations r join users u on r.student_id=u.user_id where u.username=$1 and r.course_id=$2',[username,course_id]
        );
        if(alreadyEnrolled.rows.length > 0){
            return res.redirect(
                `/instructor/course/${course_id}?regStatusMsg=Dude.... student already registered to this course&regStatusType=error`
            );
        }

        // check credit limit
        var credits=0;
        const registered=await pool.query(
            'select * from registrations r join courses c on r.course_id=c.course_id where r.student_id=$1',[student_id]
        );
        registered.rows.forEach(course => {
            credits+=course.credits;
        });
        credits+=courseExists.rows[0].credits;
        console.log(credits);
        const insertCourse=await pool.query(
            'insert into registrations(student_id,course_id,status) values($1,$2,\'success\')',[student_id,course_id]
        );
        if(credits>24){
            return res.redirect(
                `/instructor/course/${course_id}?regStatusMsg=Dude.... Warning: student is registered for more than 24 credits &regStatusType=error`
            );
        }
        return res.redirect(
            `/instructor/course/${course_id}?regStatusMsg=Dude.... student added succesfully&regStatusType=success`
        );

    } catch (err) {
        console.error(err);
        res.status(500).send("couldnt add student from instructor page");
    }
});


// TODO: Implement student removal
// 1. Delete from Registrations
app.post('/instructor/remove-student', isAuthenticated, isInstructor, async (req, res) => {
    try {
        const { student_id, course_id } = req.body;

        const student = await pool.query(
            'SELECT * FROM registrations WHERE student_id=$1 AND course_id=$2',
            [student_id, course_id]
        );

        if (student.rows.length == 0) {
            return res.redirect(
                `/instructor/course/${course_id}?regStatusMsg=Dude.... student not even registered to your course&regStatusType=error`
            );
        }

        await pool.query(
            'DELETE FROM registrations WHERE student_id=$1 AND course_id=$2',
            [student_id, course_id]
        );

        return res.redirect(
            `/instructor/course/${course_id}?regStatusMsg=Dude.... student removed successfully&regStatusType=success`
        );

    } catch (err) {
        console.error(err);
        return res.status(500).send("Couldn't remove student");
    }
});




app.listen(port, () => {
    console.log(`Server running at http://localhost:${port}`);
});
